/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT allwinner_sun8i_t153_ccu_clk

#include <errno.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/syscon.h>
#include <zephyr/dt-bindings/clock/sun8i_t153_ccu.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/util.h>

/* T153 User Manual V0.91 §4.1.7.1: PLL_PERI0_CTRL_REG */
#define T153_CCU_PLL_PERI0_CTRL_REG    0x00a0U
#define T153_CCU_PLL_PERI0_EN          BIT(31)
#define T153_CCU_PLL_PERI0_OUTPUT_GATE BIT(27)
#define T153_CCU_PLL_PERI0_P0          GENMASK(18, 16)
#define T153_CCU_PLL_PERI0_N           GENMASK(15, 8)
#define T153_CCU_PLL_PERI0_P2          GENMASK(4, 2)
#define T153_CCU_PLL_PERI0_M1          BIT(1)

/* T153 User Manual V0.91 §4.1.7.24: AHB_CLK_REG */
#define T153_CCU_AHB_CLK_REG     0x0500U
#define T153_CCU_AHB_CLK_SRC_SEL GENMASK(25, 24)
#define T153_CCU_AHB_CLK_M       GENMASK(4, 0)

/* AHB and APB1 share the same parent mux encoding. */
#define T153_CCU_BUS_SRC_HOSC       0U
#define T153_CCU_BUS_SRC_IOSC       2U
#define T153_CCU_BUS_SRC_PERI0_600M 3U

/* T153 User Manual V0.91 §4.1.7.26: APB1_CLK_REG */
#define T153_CCU_APB1_CLK_REG     0x0518U
#define T153_CCU_APB1_CLK_SRC_SEL GENMASK(25, 24)
#define T153_CCU_APB1_CLK_M       GENMASK(4, 0)

/* T153 User Manual V0.91 §4.1.7.27: APB_UART_CLK_REG */
#define T153_CCU_APB_UART_CLK_REG     0x0538U
#define T153_CCU_APB_UART_CLK_SRC_SEL GENMASK(26, 24)
#define T153_CCU_APB_UART_CLK_M       GENMASK(4, 0)

#define T153_CCU_APB_UART_SRC_HOSC       0U
#define T153_CCU_APB_UART_SRC_IOSC       2U
#define T153_CCU_APB_UART_SRC_PERI0_600M 3U
#define T153_CCU_APB_UART_SRC_PERI0_480M 4U

/* T153 User Manual V0.91 §4.1.7.86 - §4.1.7.95: UART0..9_GAR_REG (0x0e1c reserved) */
#define T153_CCU_UART0_GAR_REG        0x0e00U
#define T153_CCU_UART1_GAR_REG        0x0e04U
#define T153_CCU_UART2_GAR_REG        0x0e08U
#define T153_CCU_UART3_GAR_REG        0x0e0cU
#define T153_CCU_UART4_GAR_REG        0x0e10U
#define T153_CCU_UART5_GAR_REG        0x0e14U
#define T153_CCU_UART6_GAR_REG        0x0e18U
#define T153_CCU_UART7_GAR_REG        0x0e20U
#define T153_CCU_UART8_GAR_REG        0x0e24U
#define T153_CCU_UART9_GAR_REG        0x0e28U
#define T153_CCU_UART_GAR_APB_CLK_EN  BIT(0)

/* T153 User Manual V0.91 §4.1.7.96 - §4.1.7.101: TWI0..5_GAR_REG */
#define T153_CCU_TWI0_GAR_REG       0x0e80U
#define T153_CCU_TWI1_GAR_REG       0x0e84U
#define T153_CCU_TWI2_GAR_REG       0x0e88U
#define T153_CCU_TWI3_GAR_REG       0x0e8cU
#define T153_CCU_TWI4_GAR_REG       0x0e90U
#define T153_CCU_TWI5_GAR_REG       0x0e94U
#define T153_CCU_TWI_GAR_APB_CLK_EN BIT(0)

/* T153 User Manual V0.91 §4.1.7.102 - §4.1.7.111: SPI0..3_CLK_REG & GAR_REG */
#define T153_CCU_SPI0_CLK_REG     0x0f00U
#define T153_CCU_SPI0_GAR_REG     0x0f04U
#define T153_CCU_SPI1_CLK_REG     0x0f08U
#define T153_CCU_SPI1_GAR_REG     0x0f0cU
#define T153_CCU_SPI2_CLK_REG     0x0f10U
#define T153_CCU_SPI2_GAR_REG     0x0f14U
#define T153_CCU_SPI3_CLK_REG     0x0f20U
#define T153_CCU_SPI3_GAR_REG     0x0f24U
#define T153_CCU_SPI_CLK_GATING   BIT(31)
#define T153_CCU_SPI_CLK_SRC_SEL  GENMASK(26, 24)
#define T153_CCU_SPI_CLK_FACTOR_N GENMASK(12, 8)
#define T153_CCU_SPI_CLK_FACTOR_M GENMASK(4, 0)
#define T153_CCU_SPI_GAR_AHB_CLK_EN BIT(0)

#define T153_CCU_SPI_SRC_HOSC       0U
#define T153_CCU_SPI_SRC_PERI0_480M 1U
#define T153_CCU_SPI_SRC_PERI0_300M 2U
#define T153_CCU_SPI_SRC_PERI0_200M 3U

struct t153_ccu_clk;

struct t153_ccu_clk_ops {
	int (*on)(const struct device *dev, const struct t153_ccu_clk *clk);
	int (*off)(const struct device *dev, const struct t153_ccu_clk *clk);
	int (*get_rate)(const struct device *dev, const struct t153_ccu_clk *clk, uint32_t *rate);
	int (*set_rate)(const struct device *dev, const struct t153_ccu_clk *clk, uint32_t rate);
};

/* Common header embedded in every clock node; reg is a CCU-relative offset. */
struct t153_ccu_clk {
	uint16_t id;	/* clock id */
	uint16_t reg;	/* clock reg offset relative to CCU base */
	const struct t153_ccu_clk_ops *ops;	/* clock ops */
};

/* External input clock provided by Devicetree (e.g. HOSC, IOSC). */
struct t153_ccu_ext {
	struct t153_ccu_clk common;
	const struct device *dev;
	clock_control_subsys_t subsys;
};

/*
 * Integer PLL VCO: rate = parent * N / M1.
 * N and M1 are decoded factors (register field + 1).
 *
 * PLL_PERI0 example (T153 User Manual, section 4.1.7.1):
 *
 *   HOSC (24 MHz) -> x N / M1 -> VCO
 *                               +-- / P0 -> PERI0PLL2X (default 1.2 GHz)
 *                               +-- / P1 -> PERI0_800M (default 800 MHz)
 *                               +-- / P2 -> PERI0_480M (default 480 MHz)
 *
 * P0/P1/P2 are decoded divisors (register field + 1). The output clocks
 * serve as parents for modules and further fixed dividers, e.g.
 * PERI0PLL2X / 2 -> PERI0_600M.
 * This descriptor covers the VCO; output dividers are separate clock nodes.
 */
struct t153_ccu_pll {
	struct t153_ccu_clk common;
	const struct t153_ccu_clk *parent;	/* clock src of pll */
	uint32_t en_mask;
	uint32_t n_mask;
	uint32_t m1_mask;
};

/* Fixed integer divider tap: rate = parent / div. */
struct t153_ccu_fixed_div {
	struct t153_ccu_clk common;
	const struct t153_ccu_clk *parent;
	uint8_t div;
};

/* Gate node. */
struct t153_ccu_gate {
	struct t153_ccu_clk common;
	const struct t153_ccu_clk *parent;
	uint32_t gate_mask;
};

/* Parent clock. */
struct t153_ccu_mux_parent {
	uint8_t mux_val;
	const struct t153_ccu_clk *clk;
};

/* Composite clock with optional gate, mux, and linear M/N dividers (field + 1). */
struct t153_ccu_composite {
	struct t153_ccu_clk common;
	uint32_t gate_mask;
	uint32_t mux_mask;
	uint32_t m_mask;
	uint32_t n_mask;
	uint8_t set_source; /* Mux value selected by set_rate(). */
	const struct t153_ccu_mux_parent *parents;
	size_t num_parents;
};

struct t153_ccu_config {
	const struct device *syscon;
	const struct t153_ccu_ext *const *ext_clocks;
	size_t num_ext_clocks;
	const struct t153_ccu_clk *const *clocks;
	size_t num_clocks;
};

struct t153_ccu_data {
	struct k_spinlock lock;
};

static const struct t153_ccu_clk *t153_ccu_find_clock(const struct t153_ccu_config *config,
						      uint32_t id)
{
	for (size_t i = 0; i < config->num_clocks; i++) {
		if (config->clocks[i]->id == id) {
			return config->clocks[i];
		}
	}

	return NULL;
}

static int t153_ccu_clk_get_rate(const struct device *dev, const struct t153_ccu_clk *clk,
				 uint32_t *rate)
{
	if ((clk == NULL) || (clk->ops->get_rate == NULL)) {
		return -ENOTSUP;
	}

	return clk->ops->get_rate(dev, clk, rate);
}

static int t153_ccu_update_gate(const struct device *dev, uint16_t reg, uint32_t mask, bool enable)
{
	const struct t153_ccu_config *config = dev->config;
	struct t153_ccu_data *data = dev->data;
	k_spinlock_key_t key;
	int ret;

	key = k_spin_lock(&data->lock);
	ret = syscon_update_bits(config->syscon, reg, mask, enable ? mask : 0U);
	k_spin_unlock(&data->lock, key);

	return ret;
}

static int t153_ccu_ext_get_rate(const struct device *dev, const struct t153_ccu_clk *clk,
				 uint32_t *rate)
{
	const struct t153_ccu_ext *ext = CONTAINER_OF(clk, struct t153_ccu_ext, common);

	ARG_UNUSED(dev);
	return clock_control_get_rate(ext->dev, ext->subsys, rate);
}

static int t153_ccu_pll_get_rate(const struct device *dev, const struct t153_ccu_clk *clk,
				 uint32_t *rate)
{
	const struct t153_ccu_config *config = dev->config;
	const struct t153_ccu_pll *pll = CONTAINER_OF(clk, struct t153_ccu_pll, common);
	uint32_t reg, parent_rate, n, m1;
	uint64_t vco_rate;
	int ret;

	ret = syscon_read_reg(config->syscon, clk->reg, &reg);
	if (ret < 0) {
		return ret;
	}
	if ((reg & pll->en_mask) != pll->en_mask) {
		*rate = 0U;
		return 0;
	}

	ret = t153_ccu_clk_get_rate(dev, pll->parent, &parent_rate);
	if (ret < 0) {
		return ret;
	}

	n = FIELD_GET(pll->n_mask, reg) + 1U;
	m1 = FIELD_GET(pll->m1_mask, reg) + 1U;
	vco_rate = ((uint64_t)parent_rate * n) / m1;
	if (vco_rate > UINT32_MAX) {
		return -ERANGE;
	}

	*rate = (uint32_t)vco_rate;
	return 0;
}

static int t153_ccu_fixed_div_get_rate(const struct device *dev, const struct t153_ccu_clk *clk,
				       uint32_t *rate)
{
	const struct t153_ccu_fixed_div *fdiv =
		CONTAINER_OF(clk, struct t153_ccu_fixed_div, common);
	uint32_t parent_rate;
	int ret;

	ret = t153_ccu_clk_get_rate(dev, fdiv->parent, &parent_rate);
	if (ret < 0) {
		return ret;
	}

	*rate = parent_rate / fdiv->div;
	return 0;
}

static int t153_ccu_gate_on(const struct device *dev, const struct t153_ccu_clk *clk)
{
	const struct t153_ccu_gate *gate = CONTAINER_OF(clk, struct t153_ccu_gate, common);

	return t153_ccu_update_gate(dev, clk->reg, gate->gate_mask, true);
}

static int t153_ccu_gate_off(const struct device *dev, const struct t153_ccu_clk *clk)
{
	const struct t153_ccu_gate *gate = CONTAINER_OF(clk, struct t153_ccu_gate, common);

	return t153_ccu_update_gate(dev, clk->reg, gate->gate_mask, false);
}

static int t153_ccu_gate_get_rate(const struct device *dev, const struct t153_ccu_clk *clk,
				  uint32_t *rate)
{
	const struct t153_ccu_gate *gate = CONTAINER_OF(clk, struct t153_ccu_gate, common);

	return t153_ccu_clk_get_rate(dev, gate->parent, rate);
}

static const struct t153_ccu_clk *
t153_ccu_find_parent(const struct t153_ccu_composite *clock, uint8_t mux_val)
{
	for (size_t i = 0; i < clock->num_parents; i++) {
		if (clock->parents[i].mux_val == mux_val) {
			return clock->parents[i].clk;
		}
	}

	return NULL;
}

static int t153_ccu_linear_div_encode(uint32_t mask, uint32_t divisor, uint32_t *bits)
{
	if (mask == 0U) {
		if (divisor != 1U) {
			return -EINVAL;
		}
		*bits = 0U;
		return 0;
	}
	if ((divisor == 0U) || (divisor > (FIELD_GET(mask, mask) + 1U))) {
		return -EINVAL;
	}

	*bits = FIELD_PREP(mask, divisor - 1U);
	return 0;
}

static int t153_ccu_composite_on(const struct device *dev, const struct t153_ccu_clk *clk)
{
	const struct t153_ccu_composite *clock =
		CONTAINER_OF(clk, struct t153_ccu_composite, common);

	return t153_ccu_update_gate(dev, clk->reg, clock->gate_mask, true);
}

static int t153_ccu_composite_off(const struct device *dev, const struct t153_ccu_clk *clk)
{
	const struct t153_ccu_composite *clock =
		CONTAINER_OF(clk, struct t153_ccu_composite, common);

	return t153_ccu_update_gate(dev, clk->reg, clock->gate_mask, false);
}

static int t153_ccu_composite_get_rate(const struct device *dev, const struct t153_ccu_clk *clk,
				       uint32_t *rate)
{
	const struct t153_ccu_config *config = dev->config;
	const struct t153_ccu_composite *clock =
		CONTAINER_OF(clk, struct t153_ccu_composite, common);
	const struct t153_ccu_clk *parent;
	uint32_t reg, parent_rate, div_m, div_n;
	uint8_t source;
	int ret;

	ret = syscon_read_reg(config->syscon, clk->reg, &reg);
	if (ret < 0) {
		return ret;
	}

	source = clock->mux_mask == 0U ? 0U : FIELD_GET(clock->mux_mask, reg);
	parent = t153_ccu_find_parent(clock, source);
	ret = t153_ccu_clk_get_rate(dev, parent, &parent_rate);
	if (ret < 0) {
		return ret;
	}

	div_m = clock->m_mask == 0U ? 1U : (FIELD_GET(clock->m_mask, reg) + 1U);
	div_n = clock->n_mask == 0U ? 1U : (FIELD_GET(clock->n_mask, reg) + 1U);
	*rate = parent_rate / div_m / div_n;

	return 0;
}

static int t153_ccu_find_dividers(uint32_t parent_rate, uint32_t target_rate,
				  uint32_t max_m, uint32_t max_n,
				  uint32_t *div_m, uint32_t *div_n)
{
	ARG_UNUSED(parent_rate);
	ARG_UNUSED(target_rate);
	ARG_UNUSED(max_m);
	ARG_UNUSED(max_n);
	ARG_UNUSED(div_m);
	ARG_UNUSED(div_n);

	/* TODO: Select M/N divisors for the requested rate. */
	return -ENOSYS;
}

static int t153_ccu_composite_set_rate(const struct device *dev, const struct t153_ccu_clk *clk,
				       uint32_t rate)
{
	const struct t153_ccu_config *config = dev->config;
	struct t153_ccu_data *data = dev->data;
	const struct t153_ccu_composite *clock =
		CONTAINER_OF(clk, struct t153_ccu_composite, common);
	const struct t153_ccu_clk *parent;
	uint32_t parent_rate, max_m, max_n, div_m, div_n;
	uint32_t reg, m_bits, n_bits, mask, value;
	k_spinlock_key_t key;
	int ret;

	if (rate == 0U) {
		return -EINVAL;
	}

	parent = t153_ccu_find_parent(clock, clock->set_source);
	ret = t153_ccu_clk_get_rate(dev, parent, &parent_rate);
	if (ret < 0) {
		return ret;
	}
	if (parent_rate == 0U) {
		return -EIO;
	}

	/* Parent lookup and divisor selection must remain outside the spinlock. */
	max_m = clock->m_mask == 0U ? 1U : (FIELD_GET(clock->m_mask, clock->m_mask) + 1U);
	max_n = clock->n_mask == 0U ? 1U : (FIELD_GET(clock->n_mask, clock->n_mask) + 1U);
	ret = t153_ccu_find_dividers(parent_rate, rate, max_m, max_n, &div_m, &div_n);
	if (ret < 0) {
		return ret;
	}

	ret = t153_ccu_linear_div_encode(clock->m_mask, div_m, &m_bits);
	if (ret < 0) {
		return ret;
	}
	ret = t153_ccu_linear_div_encode(clock->n_mask, div_n, &n_bits);
	if (ret < 0) {
		return ret;
	}
	if ((clock->mux_mask != 0U) &&
	    (clock->set_source > FIELD_GET(clock->mux_mask, clock->mux_mask))) {
		return -EINVAL;
	}

	mask = clock->mux_mask | clock->m_mask | clock->n_mask;
	value = (clock->mux_mask == 0U ? 0U : FIELD_PREP(clock->mux_mask, clock->set_source)) |
		m_bits | n_bits;

	key = k_spin_lock(&data->lock);
	ret = syscon_read_reg(config->syscon, clk->reg, &reg);
	if (ret < 0) {
		goto out;
	}

	/* Disable the gate before changing the source or dividers. */
	ret = syscon_update_bits(config->syscon, clk->reg, clock->gate_mask, 0U);
	if (ret < 0) {
		goto out;
	}
	ret = syscon_update_bits(config->syscon, clk->reg, mask, value);
	if (ret < 0) {
		goto out;
	}
	if ((reg & clock->gate_mask) != 0U) {
		ret = syscon_update_bits(config->syscon, clk->reg, clock->gate_mask,
					 clock->gate_mask);
	}

out:
	k_spin_unlock(&data->lock, key);
	return ret;
}

static const struct t153_ccu_clk_ops t153_ccu_ext_ops = {
	.get_rate = t153_ccu_ext_get_rate,
};

static const struct t153_ccu_clk_ops t153_ccu_pll_ops = {
	.get_rate = t153_ccu_pll_get_rate,
};

static const struct t153_ccu_clk_ops t153_ccu_fixed_div_ops = {
	.get_rate = t153_ccu_fixed_div_get_rate,
};

static const struct t153_ccu_clk_ops t153_ccu_gate_ops = {
	.on = t153_ccu_gate_on,
	.off = t153_ccu_gate_off,
	.get_rate = t153_ccu_gate_get_rate,
};

static const struct t153_ccu_clk_ops t153_ccu_composite_ro_ops = {
	.get_rate = t153_ccu_composite_get_rate,
};

static const struct t153_ccu_clk_ops t153_ccu_composite_ops = {
	.on = t153_ccu_composite_on,
	.off = t153_ccu_composite_off,
	.get_rate = t153_ccu_composite_get_rate,
	.set_rate = t153_ccu_composite_set_rate,
};

#define T153_CCU_PARENT(_mux, _clk)                                                                \
	{.mux_val = (_mux), .clk = &(_clk).common}

#define T153_CCU_FIXED_DIV(_name, _parent, _div)                                                   \
	static const struct t153_ccu_fixed_div _name = {                                           \
		.common = {.ops = &t153_ccu_fixed_div_ops},                                        \
		.parent = &(_parent).common,                                                       \
		.div = (_div),                                                                     \
	}

#define T153_CCU_GATE(_name, _id, _reg, _mask, _parent)                                            \
	static const struct t153_ccu_gate _name = {                                                \
		.common = {                                                                        \
			.id = (_id),                                                               \
			.reg = (_reg),                                                             \
			.ops = &t153_ccu_gate_ops,                                                 \
		},                                                                                 \
		.parent = &(_parent).common,                                                       \
		.gate_mask = (_mask),                                                              \
	}

#define T153_CCU_COMPOSITE_DEF(_name, _id, _reg, _ops, _parents, ...)                              \
	static const struct t153_ccu_composite _name = {                                           \
		.common = {                                                                        \
			.id = (_id),                                                               \
			.reg = (_reg),                                                             \
			.ops = &(_ops),                                                            \
		},                                                                                 \
		.parents = (_parents),                                                             \
		.num_parents = ARRAY_SIZE(_parents),                                               \
		__VA_ARGS__                                                                        \
	}

#define T153_CCU_COMPOSITE(_name, _id, _reg, _parents, ...)                                        \
	T153_CCU_COMPOSITE_DEF(_name, _id, _reg, t153_ccu_composite_ops, _parents, __VA_ARGS__)

#define T153_CCU_COMPOSITE_RO(_name, _id, _reg, _parents, ...)                                     \
	T153_CCU_COMPOSITE_DEF(_name, _id, _reg, t153_ccu_composite_ro_ops, _parents, __VA_ARGS__)

#define T153_CCU_SPI_CLK(_name, _id, _reg)                                                         \
	T153_CCU_COMPOSITE(_name, _id, _reg, t153_ccu_spi_parents,                                 \
			   .gate_mask = T153_CCU_SPI_CLK_GATING,                                   \
			   .mux_mask = T153_CCU_SPI_CLK_SRC_SEL,                                   \
			   .m_mask = T153_CCU_SPI_CLK_FACTOR_M,                                    \
			   .n_mask = T153_CCU_SPI_CLK_FACTOR_N,                                    \
			   .set_source = T153_CCU_SPI_SRC_HOSC)

#define T153_CCU_SPI_AHB_CLK(_name, _id, _reg)                                                     \
	T153_CCU_GATE(_name, _id, _reg, T153_CCU_SPI_GAR_AHB_CLK_EN, t153_ccu_ahb_clk)

#define T153_CCU_UART_CLK(_name, _id, _reg)                                                        \
	T153_CCU_GATE(_name, _id, _reg, T153_CCU_UART_GAR_APB_CLK_EN, t153_ccu_apb_uart_clk)

#define T153_CCU_TWI_CLK(_name, _id, _reg)                                                         \
	T153_CCU_GATE(_name, _id, _reg, T153_CCU_TWI_GAR_APB_CLK_EN, t153_ccu_apb1_clk)

/* External input clocks from Devicetree. */
static const struct t153_ccu_ext t153_ccu_hosc_clk = {
	.common = {.ops = &t153_ccu_ext_ops},
	.dev = DEVICE_DT_GET(DT_INST_CLOCKS_CTLR_BY_NAME(0, hosc)),
	.subsys = CLOCK_CONTROL_SUBSYS_ALL,
};

static const struct t153_ccu_ext t153_ccu_iosc_clk = {
	.common = {.ops = &t153_ccu_ext_ops},
	.dev = DEVICE_DT_GET(DT_INST_CLOCKS_CTLR_BY_NAME(0, iosc)),
	.subsys = CLOCK_CONTROL_SUBSYS_ALL,
};

static const struct t153_ccu_ext *const t153_ccu_ext_clocks[] = {
	&t153_ccu_hosc_clk,
	&t153_ccu_iosc_clk,
};

/* PLL_PERI0 VCO and derived taps. */
static const struct t153_ccu_pll t153_ccu_pll_peri0_vco = {
	.common = {.reg = T153_CCU_PLL_PERI0_CTRL_REG, .ops = &t153_ccu_pll_ops},
	.parent = &t153_ccu_hosc_clk.common,
	.en_mask = T153_CCU_PLL_PERI0_EN | T153_CCU_PLL_PERI0_OUTPUT_GATE,
	.n_mask = T153_CCU_PLL_PERI0_N,
	.m1_mask = T153_CCU_PLL_PERI0_M1,
};

static const struct t153_ccu_mux_parent t153_ccu_pll_peri0_vco_parent[] = {
	T153_CCU_PARENT(0U, t153_ccu_pll_peri0_vco),
};

T153_CCU_COMPOSITE_RO(t153_ccu_pll_peri0_2x, 0U, T153_CCU_PLL_PERI0_CTRL_REG,
		      t153_ccu_pll_peri0_vco_parent, .m_mask = T153_CCU_PLL_PERI0_P0);
T153_CCU_COMPOSITE_RO(t153_ccu_pll_peri0_480m, 0U, T153_CCU_PLL_PERI0_CTRL_REG,
		      t153_ccu_pll_peri0_vco_parent, .m_mask = T153_CCU_PLL_PERI0_P2);

T153_CCU_FIXED_DIV(t153_ccu_pll_peri0_600m, t153_ccu_pll_peri0_2x, 2U);
T153_CCU_FIXED_DIV(t153_ccu_pll_peri0_400m, t153_ccu_pll_peri0_2x, 3U);
T153_CCU_FIXED_DIV(t153_ccu_pll_peri0_300m, t153_ccu_pll_peri0_600m, 2U);
T153_CCU_FIXED_DIV(t153_ccu_pll_peri0_200m, t153_ccu_pll_peri0_400m, 2U);

/* Shared bus clocks (LOSC omitted until RTC CCU driver is added). */
static const struct t153_ccu_mux_parent t153_ccu_bus_parents[] = {
	T153_CCU_PARENT(T153_CCU_BUS_SRC_HOSC, t153_ccu_hosc_clk),
	T153_CCU_PARENT(T153_CCU_BUS_SRC_IOSC, t153_ccu_iosc_clk),
	T153_CCU_PARENT(T153_CCU_BUS_SRC_PERI0_600M, t153_ccu_pll_peri0_600m),
};

T153_CCU_COMPOSITE_RO(t153_ccu_ahb_clk, 0U, T153_CCU_AHB_CLK_REG, t153_ccu_bus_parents,
		      .mux_mask = T153_CCU_AHB_CLK_SRC_SEL, .m_mask = T153_CCU_AHB_CLK_M);

T153_CCU_COMPOSITE_RO(t153_ccu_apb1_clk, 0U, T153_CCU_APB1_CLK_REG, t153_ccu_bus_parents,
		      .mux_mask = T153_CCU_APB1_CLK_SRC_SEL, .m_mask = T153_CCU_APB1_CLK_M);

static const struct t153_ccu_mux_parent t153_ccu_apb_uart_parents[] = {
	T153_CCU_PARENT(T153_CCU_APB_UART_SRC_HOSC, t153_ccu_hosc_clk),
	T153_CCU_PARENT(T153_CCU_APB_UART_SRC_IOSC, t153_ccu_iosc_clk),
	T153_CCU_PARENT(T153_CCU_APB_UART_SRC_PERI0_600M, t153_ccu_pll_peri0_600m),
	T153_CCU_PARENT(T153_CCU_APB_UART_SRC_PERI0_480M, t153_ccu_pll_peri0_480m),
};

T153_CCU_COMPOSITE_RO(t153_ccu_apb_uart_clk, 0U, T153_CCU_APB_UART_CLK_REG,
		      t153_ccu_apb_uart_parents, .mux_mask = T153_CCU_APB_UART_CLK_SRC_SEL,
		      .m_mask = T153_CCU_APB_UART_CLK_M);

/* SPI0..3 module clocks and AHB bus gates. */
static const struct t153_ccu_mux_parent t153_ccu_spi_parents[] = {
	T153_CCU_PARENT(T153_CCU_SPI_SRC_HOSC, t153_ccu_hosc_clk),
	T153_CCU_PARENT(T153_CCU_SPI_SRC_PERI0_480M, t153_ccu_pll_peri0_480m),
	T153_CCU_PARENT(T153_CCU_SPI_SRC_PERI0_300M, t153_ccu_pll_peri0_300m),
	T153_CCU_PARENT(T153_CCU_SPI_SRC_PERI0_200M, t153_ccu_pll_peri0_200m),
};

T153_CCU_SPI_CLK(t153_ccu_spi0_clk, CLK_SPI0, T153_CCU_SPI0_CLK_REG);
T153_CCU_SPI_CLK(t153_ccu_spi1_clk, CLK_SPI1, T153_CCU_SPI1_CLK_REG);
T153_CCU_SPI_CLK(t153_ccu_spi2_clk, CLK_SPI2, T153_CCU_SPI2_CLK_REG);
T153_CCU_SPI_CLK(t153_ccu_spi3_clk, CLK_SPI3, T153_CCU_SPI3_CLK_REG);

T153_CCU_SPI_AHB_CLK(t153_ccu_spi0_ahb_clk, CLK_BUS_SPI0_AHB, T153_CCU_SPI0_GAR_REG);
T153_CCU_SPI_AHB_CLK(t153_ccu_spi1_ahb_clk, CLK_BUS_SPI1_AHB, T153_CCU_SPI1_GAR_REG);
T153_CCU_SPI_AHB_CLK(t153_ccu_spi2_ahb_clk, CLK_BUS_SPI2_AHB, T153_CCU_SPI2_GAR_REG);
T153_CCU_SPI_AHB_CLK(t153_ccu_spi3_ahb_clk, CLK_BUS_SPI3_AHB, T153_CCU_SPI3_GAR_REG);

/* UART0..9 APB_UART bus gates. */
T153_CCU_UART_CLK(t153_ccu_uart0_clk, CLK_BUS_UART0, T153_CCU_UART0_GAR_REG);
T153_CCU_UART_CLK(t153_ccu_uart1_clk, CLK_BUS_UART1, T153_CCU_UART1_GAR_REG);
T153_CCU_UART_CLK(t153_ccu_uart2_clk, CLK_BUS_UART2, T153_CCU_UART2_GAR_REG);
T153_CCU_UART_CLK(t153_ccu_uart3_clk, CLK_BUS_UART3, T153_CCU_UART3_GAR_REG);
T153_CCU_UART_CLK(t153_ccu_uart4_clk, CLK_BUS_UART4, T153_CCU_UART4_GAR_REG);
T153_CCU_UART_CLK(t153_ccu_uart5_clk, CLK_BUS_UART5, T153_CCU_UART5_GAR_REG);
T153_CCU_UART_CLK(t153_ccu_uart6_clk, CLK_BUS_UART6, T153_CCU_UART6_GAR_REG);
T153_CCU_UART_CLK(t153_ccu_uart7_clk, CLK_BUS_UART7, T153_CCU_UART7_GAR_REG);
T153_CCU_UART_CLK(t153_ccu_uart8_clk, CLK_BUS_UART8, T153_CCU_UART8_GAR_REG);
T153_CCU_UART_CLK(t153_ccu_uart9_clk, CLK_BUS_UART9, T153_CCU_UART9_GAR_REG);

/* TWI0..5 APB1 bus gates. */
T153_CCU_TWI_CLK(t153_ccu_twi0_clk, CLK_BUS_TWI0_APB, T153_CCU_TWI0_GAR_REG);
T153_CCU_TWI_CLK(t153_ccu_twi1_clk, CLK_BUS_TWI1_APB, T153_CCU_TWI1_GAR_REG);
T153_CCU_TWI_CLK(t153_ccu_twi2_clk, CLK_BUS_TWI2_APB, T153_CCU_TWI2_GAR_REG);
T153_CCU_TWI_CLK(t153_ccu_twi3_clk, CLK_BUS_TWI3_APB, T153_CCU_TWI3_GAR_REG);
T153_CCU_TWI_CLK(t153_ccu_twi4_clk, CLK_BUS_TWI4_APB, T153_CCU_TWI4_GAR_REG);
T153_CCU_TWI_CLK(t153_ccu_twi5_clk, CLK_BUS_TWI5_APB, T153_CCU_TWI5_GAR_REG);

/* Exported DT clocks. */
static const struct t153_ccu_clk *const t153_ccu_clocks[] = {
	&t153_ccu_twi0_clk.common,
	&t153_ccu_twi1_clk.common,
	&t153_ccu_twi2_clk.common,
	&t153_ccu_twi3_clk.common,
	&t153_ccu_twi4_clk.common,
	&t153_ccu_twi5_clk.common,
	&t153_ccu_spi0_clk.common,
	&t153_ccu_spi0_ahb_clk.common,
	&t153_ccu_spi1_clk.common,
	&t153_ccu_spi1_ahb_clk.common,
	&t153_ccu_spi2_clk.common,
	&t153_ccu_spi2_ahb_clk.common,
	&t153_ccu_spi3_clk.common,
	&t153_ccu_spi3_ahb_clk.common,
	&t153_ccu_uart0_clk.common,
	&t153_ccu_uart1_clk.common,
	&t153_ccu_uart2_clk.common,
	&t153_ccu_uart3_clk.common,
	&t153_ccu_uart4_clk.common,
	&t153_ccu_uart5_clk.common,
	&t153_ccu_uart6_clk.common,
	&t153_ccu_uart7_clk.common,
	&t153_ccu_uart8_clk.common,
	&t153_ccu_uart9_clk.common,
};

static const struct t153_ccu_config t153_ccu_config_0 = {
	.syscon = DEVICE_DT_GET(DT_INST_PARENT(0)),
	.ext_clocks = t153_ccu_ext_clocks,
	.num_ext_clocks = ARRAY_SIZE(t153_ccu_ext_clocks),
	.clocks = t153_ccu_clocks,
	.num_clocks = ARRAY_SIZE(t153_ccu_clocks),
};

static struct t153_ccu_data t153_ccu_data_0;

static int t153_ccu_init(const struct device *dev)
{
	const struct t153_ccu_config *config = dev->config;

	if (!device_is_ready(config->syscon)) {
		return -ENODEV;
	}
	for (size_t i = 0; i < config->num_ext_clocks; i++) {
		if (!device_is_ready(config->ext_clocks[i]->dev)) {
			return -ENODEV;
		}
	}

	return 0;
}

static int t153_ccu_on(const struct device *dev, clock_control_subsys_t sys)
{
	const struct t153_ccu_clk *clk = t153_ccu_find_clock(dev->config, POINTER_TO_UINT(sys));

	if ((clk == NULL) || (clk->ops->on == NULL)) {
		return -ENOTSUP;
	}

	return clk->ops->on(dev, clk);
}

static int t153_ccu_off(const struct device *dev, clock_control_subsys_t sys)
{
	const struct t153_ccu_clk *clk = t153_ccu_find_clock(dev->config, POINTER_TO_UINT(sys));

	if ((clk == NULL) || (clk->ops->off == NULL)) {
		return -ENOTSUP;
	}

	return clk->ops->off(dev, clk);
}

static int t153_ccu_get_rate(const struct device *dev, clock_control_subsys_t sys, uint32_t *rate)
{
	const struct t153_ccu_clk *clk = t153_ccu_find_clock(dev->config, POINTER_TO_UINT(sys));

	return t153_ccu_clk_get_rate(dev, clk, rate);
}

/* rate carries a frequency in Hz encoded with UINT_TO_POINTER(). */
static int t153_ccu_set_rate(const struct device *dev, clock_control_subsys_t sys,
			     clock_control_subsys_rate_t rate)
{
	const struct t153_ccu_clk *clk = t153_ccu_find_clock(dev->config, POINTER_TO_UINT(sys));

	if ((clk == NULL) || (clk->ops->set_rate == NULL)) {
		return -ENOTSUP;
	}

	return clk->ops->set_rate(dev, clk, POINTER_TO_UINT(rate));
}

BUILD_ASSERT(CONFIG_CLOCK_CONTROL_T153_CCU_INIT_PRIORITY > CONFIG_SYSCON_INIT_PRIORITY,
	     "T153 CCU must initialize after syscon");

BUILD_ASSERT(CONFIG_CLOCK_CONTROL_T153_CCU_INIT_PRIORITY > CONFIG_CLOCK_CONTROL_INIT_PRIORITY,
	     "T153 CCU must initialize after its input clock");

static DEVICE_API(clock_control, t153_ccu_api) = {
	.on = t153_ccu_on,
	.off = t153_ccu_off,
	.get_rate = t153_ccu_get_rate,
	.set_rate = t153_ccu_set_rate,
};

DEVICE_DT_INST_DEFINE(0, t153_ccu_init, NULL, &t153_ccu_data_0,
		      &t153_ccu_config_0, PRE_KERNEL_1,
		      CONFIG_CLOCK_CONTROL_T153_CCU_INIT_PRIORITY,
		      &t153_ccu_api);
