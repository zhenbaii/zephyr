/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_INCLUDE_DT_BINDINGS_PINCTRL_SUN8I_T153_PINCTRL_H_
#define ZEPHYR_INCLUDE_DT_BINDINGS_PINCTRL_SUN8I_T153_PINCTRL_H_

#define T153_BANK_A	0
#define T153_BANK_B	1
#define T153_BANK_C	2
#define T153_BANK_D	3
#define T153_BANK_E	4
#define T153_BANK_F	5
#define T153_BANK_G	6
#define T153_BANK_J	9
#define T153_BANK_K	10

/*
 * Pinmux cell encoding:
 * - Bits [3:0]: mux function selector.
 * - Bits [7:4]: reserved.
 * - Bits [15:8]: pin number within the bank.
 * - Bits [23:16]: bank index (A = 0, ..., J = 9, K = 10).
 * - Bits [31:24]: reserved.
 *
 * Reserved bits must be zero.
 */
#define T153_PINMUX(bank, pin, mux) \
	(((bank) << 16) | ((pin) << 8) | (mux))

#endif /* ZEPHYR_INCLUDE_DT_BINDINGS_PINCTRL_SUN8I_T153_PINCTRL_H_ */
