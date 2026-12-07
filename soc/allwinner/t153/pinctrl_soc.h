/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_SOC_ALLWINNER_T153_PINCTRL_SOC_H_
#define ZEPHYR_SOC_ALLWINNER_T153_PINCTRL_SOC_H_

#include <stdint.h>

#include <zephyr/devicetree.h>
#include <zephyr/sys/util.h>

enum t153_pinctrl_bias {
	T153_PINCTRL_BIAS_UNSPECIFIED,
	T153_PINCTRL_BIAS_DISABLED,
	T153_PINCTRL_BIAS_PULL_UP,
	T153_PINCTRL_BIAS_PULL_DOWN,
};

struct t153_pinctrl_pin {
	uint32_t pinmux;
	enum t153_pinctrl_bias bias;
};

typedef struct t153_pinctrl_pin pinctrl_soc_pin_t;

#define T153_DT_BIAS(node_id) \
	(DT_PROP(node_id, bias_pull_up) ? T153_PINCTRL_BIAS_PULL_UP \
	 : DT_PROP(node_id, bias_pull_down) ? T153_PINCTRL_BIAS_PULL_DOWN \
	 : DT_PROP(node_id, bias_disable) ? T153_PINCTRL_BIAS_DISABLED \
	 : T153_PINCTRL_BIAS_UNSPECIFIED)

#define T153_PINCTRL_STATE_PIN_INIT(node_id, prop, idx) \
	{ \
		.pinmux = DT_PROP_BY_IDX(node_id, prop, idx), \
		.bias = T153_DT_BIAS(node_id), \
	},

#define T153_PINCTRL_STATE_INIT(node_id, prop, idx, unused) \
	DT_FOREACH_CHILD_VARGS(DT_PHANDLE_BY_IDX(node_id, prop, idx), \
			       DT_FOREACH_PROP_ELEM, pinmux, \
			       T153_PINCTRL_STATE_PIN_INIT)

#define Z_PINCTRL_STATE_PINS_INIT(node_id, prop) \
	{DT_FOREACH_PROP_ELEM_VARGS(node_id, prop, T153_PINCTRL_STATE_INIT, 0)}

#endif /* ZEPHYR_SOC_ALLWINNER_T153_PINCTRL_SOC_H_ */
