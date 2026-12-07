/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT allwinner_sun8i_t153_pinctrl

#include <errno.h>
#include <stdbool.h>

#include <zephyr/device.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/drivers/syscon.h>
#include <zephyr/dt-bindings/pinctrl/sun8i-t153-pinctrl.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(pinctrl_t153, CONFIG_PINCTRL_LOG_LEVEL);

#define T153_PIO_BANK_OFFSET 0x80U
#define T153_PIO_BANK_STRIDE 0x80U

#define T153_PIO_BANK_CFG_OFFSET 0x00U
#define T153_PIO_BANK_PUL_OFFSET 0x30U
#define T153_PINMUX_RESERVED_MASK (GENMASK(31, 24) | GENMASK(7, 4))

static const struct device *const pio = DEVICE_DT_GET(DT_INST_PARENT(0));

static bool t153_pinctrl_pin_is_valid(uint32_t bank, uint32_t pin)
{
	static const uint8_t pins_per_bank[] = {
		[T153_BANK_A] = 24U,
		[T153_BANK_B] = 15U,
		[T153_BANK_C] = 12U,
		[T153_BANK_D] = 24U,
		[T153_BANK_E] = 10U,
		[T153_BANK_F] = 7U,
		[T153_BANK_G] = 16U,
		[T153_BANK_J] = 16U,
		[T153_BANK_K] = 12U,
	};

	return bank < ARRAY_SIZE(pins_per_bank) &&
	       pin < pins_per_bank[bank];
}

static int t153_pinctrl_set_mux(uint32_t bank, uint32_t pin, uint32_t mux)
{
	uint32_t offset = T153_PIO_BANK_OFFSET + bank * T153_PIO_BANK_STRIDE +
			  T153_PIO_BANK_CFG_OFFSET + (pin / 8U) * 4U;
	uint32_t shift = (pin % 8U) * 4U;
	uint32_t mask = 0xfU << shift;
	uint32_t value = mux << shift;

	return syscon_update_bits(pio, offset, mask, value);
}

static int t153_pinctrl_set_bias(uint32_t bank, uint32_t pin,
				enum t153_pinctrl_bias bias)
{
	uint32_t offset = T153_PIO_BANK_OFFSET + bank * T153_PIO_BANK_STRIDE +
			  T153_PIO_BANK_PUL_OFFSET + (pin / 16U) * 4U;
	uint32_t shift = (pin % 16U) * 2U;
	uint32_t mask = 0x3U << shift;
	uint32_t value;

	switch (bias) {
	case T153_PINCTRL_BIAS_UNSPECIFIED:
		return 0;
	case T153_PINCTRL_BIAS_DISABLED:
		value = 0U;
		break;
	case T153_PINCTRL_BIAS_PULL_UP:
		value = 1U;
		break;
	case T153_PINCTRL_BIAS_PULL_DOWN:
		value = 2U;
		break;
	default:
		return -EINVAL;
	}

	return syscon_update_bits(pio, offset, mask, value << shift);
}

int pinctrl_configure_pins(const pinctrl_soc_pin_t *pins, uint8_t pin_cnt, uintptr_t reg)
{
	int ret;

	ARG_UNUSED(reg);

	if (pin_cnt == 0U) {
		return 0;
	}

	if (pins == NULL) {
		LOG_ERR("Pin configuration array is NULL");
		return -EINVAL;
	}

	if (!device_is_ready(pio)) {
		LOG_ERR("PIO syscon is not ready");
		return -ENODEV;
	}

	/* Validate the entire array before changing any pin registers. */
	for (uint8_t i = 0U; i < pin_cnt; ++i) {
		uint32_t pinmux = pins[i].pinmux;
		uint32_t bank = (pinmux >> 16U) & 0xffU;
		uint32_t pin = (pinmux >> 8U) & 0xffU;

		if ((pinmux & T153_PINMUX_RESERVED_MASK) != 0U) {
			LOG_ERR("Pin %u: reserved bits set in pinmux 0x%08x", i, pinmux);
			return -EINVAL;
		}

		if (!t153_pinctrl_pin_is_valid(bank, pin)) {
			LOG_ERR("Pin %u: invalid bank %u pin %u", i, bank, pin);
			return -EINVAL;
		}

		if ((uint32_t)pins[i].bias > T153_PINCTRL_BIAS_PULL_DOWN) {
			LOG_ERR("Pin %u P%c%u: invalid bias %u", i, 'A' + bank, pin,
				(uint32_t)pins[i].bias);
			return -EINVAL;
		}
	}

	for (uint8_t i = 0U; i < pin_cnt; ++i) {
		uint32_t pinmux = pins[i].pinmux;
		uint32_t bank = (pinmux >> 16U) & 0xffU;
		uint32_t pin = (pinmux >> 8U) & 0xffU;
		uint32_t mux = pinmux & 0xfU;

		ret = t153_pinctrl_set_bias(bank, pin, pins[i].bias);
		if (ret != 0) {
			LOG_ERR("Pin %u P%c%u: bias update failed (%d)", i, 'A' + bank, pin,
				ret);
			return ret;
		}

		ret = t153_pinctrl_set_mux(bank, pin, mux);
		if (ret != 0) {
			LOG_ERR("Pin %u P%c%u: mux update failed (%d)", i, 'A' + bank, pin,
				ret);
			return ret;
		}
	}

	return 0;
}

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) == 1,
	     "T153 pinctrl requires exactly one enabled controller");

#define T153_PINCTRL_BIAS_COUNT(node_id)                                                   \
	(DT_PROP(node_id, bias_disable) + DT_PROP(node_id, bias_pull_up) +                  \
	 DT_PROP(node_id, bias_pull_down))

#define T153_PINCTRL_ASSERT_GROUP(node_id)                                                 \
	BUILD_ASSERT(T153_PINCTRL_BIAS_COUNT(node_id) <= 1,                                 \
		     "T153 pinctrl group must specify at most one bias property");

#define T153_PINCTRL_ASSERT_STATE(node_id, unused)                                         \
	DT_FOREACH_CHILD(node_id, T153_PINCTRL_ASSERT_GROUP)

#define T153_PINCTRL_ASSERT_CONTROLLER(node_id)                                            \
	DT_FOREACH_CHILD_VARGS(node_id, T153_PINCTRL_ASSERT_STATE, 0)

DT_FOREACH_STATUS_OKAY(DT_DRV_COMPAT, T153_PINCTRL_ASSERT_CONTROLLER)
