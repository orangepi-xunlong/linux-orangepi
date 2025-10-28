/*
 * Copyright (c) 2025 HiSilicon (Shanghai) Technologies Co., Ltd.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 * 
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * 
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see
 * <https://www.gnu.org/licenses/>.
 */
#ifndef __VENDOR_LINUX_GPIO_H
#define __VENDOR_LINUX_GPIO_H

#include <linux/errno.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/interrupt.h>
#include <linux/irq.h>
#include <linux/irqchip/chained_irq.h>
#include <linux/gpio/driver.h>
#include <linux/device.h>
#include <linux/amba/bus.h>

#define VENDOR_GPIO_NR	8
#define VENDOR_GPIOIE  0x410
#define VENDOR_GPIOMIS 0x418
#define VENDOR_GPIOIC  0x41C

int vendor_gpio_init_clk_and_base(struct amba_device *adev, struct gpio_chip *gc,
		void __iomem *base);
int vendor_gpio_init_irq(struct amba_device *adev, struct gpio_chip *gc,
		void __iomem *base);

#endif /* __VENDOR_LINUX_GPIO_H */
