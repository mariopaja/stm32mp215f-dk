/*
 * Copyright (c) 2026 Mario Paja
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>

int main(void)
{
	printk("Hello from %s\n", CONFIG_BOARD_TARGET);
	while (1) {
		k_msleep(5000);
		printk("[m33] uptime %u ms\n", k_uptime_get_32());
	}
	return 0;
}
