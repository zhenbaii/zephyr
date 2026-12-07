/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT allwinner_sun8i_t153_wdt

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/clock.h>
#include <zephyr/sys/device_mmio.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(wdt_allwinner_t153, CONFIG_WDT_LOG_LEVEL);

#define T153_WDT_INPUT_CLOCK_HZ 24000000U

#define T153_WDT_IRQ_EN_REG 0x00U

#define T153_WDT_CTRL_REG 0x0cU
#define T153_WDT_CTRL_REG_RESTART BIT(0)
#define T153_WDT_CTRL_REG_KEY_FIELD GENMASK(12, 1)
#define T153_WDT_CTRL_REG_KEY_VALUE 0xa57U

#define T153_WDT_CFG_REG 0x10U
#define T153_WDT_CFG_REG_KEY_FIELD GENMASK(31, 16)
#define T153_WDT_CFG_REG_CONFIG_FIELD GENMASK(1, 0)
#define T153_WDT_CFG_REG_RESET_SOC 0x1U
#define T153_WDT_CFG_REG_KEY_VALUE 0x16aaU

#define T153_WDT_MODE_REG 0x14U
#define T153_WDT_MODE_REG_KEY_FIELD GENMASK(31, 16)
#define T153_WDT_MODE_REG_INTERVAL_VALUE GENMASK(9, 4)
#define T153_WDT_MODE_REG_ENABLE BIT(0)
#define T153_WDT_MODE_REG_KEY_VALUE 0x16aaU

struct t153_wdt_config {
	DEVICE_MMIO_ROM;
	const struct device *clock_dev;
};

struct t153_wdt_data {
	DEVICE_MMIO_RAM;
	struct k_spinlock lock;
	uint8_t timeout_code;
	bool timeout_installed;
	bool running;
};

static int t153_wdt_disable(const struct device *dev)
{
	struct t153_wdt_data *data = dev->data;
	uintptr_t base = DEVICE_MMIO_GET(dev);
	k_spinlock_key_t key;

	key = k_spin_lock(&data->lock);
	if (!data->running) {
		k_spin_unlock(&data->lock, key);
		return -EFAULT;
	}
	sys_write32(FIELD_PREP(T153_WDT_MODE_REG_KEY_FIELD, T153_WDT_MODE_REG_KEY_VALUE),
		    base + T153_WDT_MODE_REG);

	data->running = false;
	data->timeout_installed = false;
	k_spin_unlock(&data->lock, key);
	return 0;
}

static int t153_wdt_timeout_to_code(uint32_t timeout_ms, uint8_t *code)
{
	if ((timeout_ms < 500U) || (timeout_ms > 64000U)) {
		return -EINVAL;
	}

	/* At 24 MHz/750: 0.5 s, 1..6 s in 1 s steps, then 8..64 s in 2 s steps. */
	if (timeout_ms == 500U) {
		*code = 0U;
	} else if (timeout_ms <= 6000U) {
		*code = DIV_ROUND_UP(timeout_ms, MSEC_PER_SEC);
	} else {
		*code = 6U + DIV_ROUND_UP(timeout_ms - 6000U, 2U * MSEC_PER_SEC);
	}

	return 0;
}

static int t153_wdt_install_timeout(const struct device *dev,
				    const struct wdt_timeout_cfg *cfg)
{
	struct t153_wdt_data *data = dev->data;
	k_spinlock_key_t key;
	int ret;

	if (cfg == NULL) {
		return -EINVAL;
	}

	key = k_spin_lock(&data->lock);
	if (data->running) {
		ret = -EBUSY;
	} else if (data->timeout_installed) {
		ret = -ENOMEM;
	} else if ((cfg->flags != WDT_FLAG_RESET_SOC) || (cfg->callback != NULL) ||
		   (cfg->window.min != 0U)) {
		ret = -ENOTSUP;
#if defined(CONFIG_WDT_MULTISTAGE)
	} else if (cfg->next != NULL) {
		ret = -ENOTSUP;
#endif
	} else {
		ret = t153_wdt_timeout_to_code(cfg->window.max, &data->timeout_code);
		if (ret == 0) {
			data->timeout_installed = true;
		}
	}
	k_spin_unlock(&data->lock, key);

	return ret;
}

static int t153_wdt_setup(const struct device *dev, uint8_t options)
{
	struct t153_wdt_data *data = dev->data;
	uintptr_t base = DEVICE_MMIO_GET(dev);
	uint32_t value;
	k_spinlock_key_t key;
	int ret = 0;

	if (options != 0U) {
		return -ENOTSUP;
	}

	key = k_spin_lock(&data->lock);
	if (data->running) {
		ret = -EBUSY;
	} else if (!data->timeout_installed) {
		ret = -EINVAL;
	} else {
		/* Mask interrupts that may have been enabled by boot firmware. */
		sys_write32(0U, base + T153_WDT_IRQ_EN_REG);

		/* Select SYS_24M_CLK/750 and request a whole-system reset. */
		value = FIELD_PREP(T153_WDT_CFG_REG_KEY_FIELD, T153_WDT_CFG_REG_KEY_VALUE) |
			 FIELD_PREP(T153_WDT_CFG_REG_CONFIG_FIELD, T153_WDT_CFG_REG_RESET_SOC);
		sys_write32(value, base + T153_WDT_CFG_REG);

		/* Program the interval while disabled, then start a fresh period. */
		value = FIELD_PREP(T153_WDT_MODE_REG_KEY_FIELD, T153_WDT_MODE_REG_KEY_VALUE) |
			 FIELD_PREP(T153_WDT_MODE_REG_INTERVAL_VALUE, data->timeout_code);
		sys_write32(value, base + T153_WDT_MODE_REG);
		sys_write32(value | T153_WDT_MODE_REG_ENABLE, base + T153_WDT_MODE_REG);
		sys_write32(FIELD_PREP(T153_WDT_CTRL_REG_KEY_FIELD,
				       T153_WDT_CTRL_REG_KEY_VALUE) | T153_WDT_CTRL_REG_RESTART,
			    base + T153_WDT_CTRL_REG);
		data->running = true;
	}
	k_spin_unlock(&data->lock, key);

	return ret;
}

static int t153_wdt_feed(const struct device *dev, int channel_id)
{
	int ret = 0;
	struct t153_wdt_data *data = dev->data;
	uintptr_t base = DEVICE_MMIO_GET(dev);
	uint32_t value = FIELD_PREP(T153_WDT_CTRL_REG_KEY_FIELD,
				    T153_WDT_CTRL_REG_KEY_VALUE) | T153_WDT_CTRL_REG_RESTART;
	k_spinlock_key_t key;

	if (channel_id != 0) {
		return -EINVAL;
	}

	key = k_spin_lock(&data->lock);
	if (!data->timeout_installed || !data->running) {
		ret = -EINVAL;
	} else {
		sys_write32(value, base + T153_WDT_CTRL_REG);
	}
	k_spin_unlock(&data->lock, key);

	return ret;
}

static DEVICE_API(wdt, t153_wdt_api) = {
	.setup = t153_wdt_setup,
	.disable = t153_wdt_disable,
	.install_timeout = t153_wdt_install_timeout,
	.feed = t153_wdt_feed,
};

static int t153_wdt_init(const struct device *dev)
{
	const struct t153_wdt_config *config = dev->config;
	struct t153_wdt_data *data = dev->data;
	uintptr_t base;
	uint32_t clock_hz;
	int ret;

	DEVICE_MMIO_MAP(dev, K_MEM_CACHE_NONE);
	base = DEVICE_MMIO_GET(dev);
	data->running = (sys_read32(base + T153_WDT_MODE_REG) &
			 T153_WDT_MODE_REG_ENABLE) != 0U;
	data->timeout_installed = false;

	if (IS_ENABLED(CONFIG_WDT_DISABLE_AT_BOOT) && data->running) {
		ret = t153_wdt_disable(dev);
		if (ret != 0) {
			return ret;
		}
	}

	if (!device_is_ready(config->clock_dev)) {
		LOG_ERR("Input clock device is not ready");
		return -ENODEV;
	}

	ret = clock_control_get_rate(config->clock_dev, NULL, &clock_hz);
	if (ret != 0) {
		LOG_ERR("Cannot read input clock rate (%d)", ret);
		return ret;
	}
	if (clock_hz != T153_WDT_INPUT_CLOCK_HZ) {
		LOG_ERR("Expected a 24 MHz input clock, got %u Hz", clock_hz);
		return -EINVAL;
	}
	return 0;
}

#define T153_WDT_INIT(inst)                                                                       \
	BUILD_ASSERT(DT_INST_NUM_CLOCKS(inst) == 1, "One input clock is required");             \
	BUILD_ASSERT(DT_PHA_NUM_CELLS_BY_IDX(DT_DRV_INST(inst), clocks, 0) == 0,                   \
		     "The input clock must use a zero-cell specifier");                         \
	static const struct t153_wdt_config t153_wdt_config_##inst = {                            \
		DEVICE_MMIO_ROM_INIT(DT_DRV_INST(inst)),                                           \
		.clock_dev = DEVICE_DT_GET(DT_INST_CLOCKS_CTLR(inst)),                          \
	};                                                                                         \
	static struct t153_wdt_data t153_wdt_data_##inst;                                          \
	DEVICE_DT_INST_DEFINE(inst, t153_wdt_init, NULL, &t153_wdt_data_##inst,                   \
			      &t153_wdt_config_##inst, POST_KERNEL,                                \
			      CONFIG_KERNEL_INIT_PRIORITY_DEVICE, &t153_wdt_api);

DT_INST_FOREACH_STATUS_OKAY(T153_WDT_INIT)
