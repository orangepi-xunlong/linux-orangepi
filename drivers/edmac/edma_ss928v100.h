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

#ifndef __EDMA_SS928V100_H__
#define __EDMA_SS928V100_H__

#include "edmacv310.h"
#define EDMAC_MAX_PERIPHERALS  32
#define EDMAC_CHANNEL_NUM 8

#define UART0_REG_BASE          0x11040000
#define UART1_REG_BASE          0x11041000
#define UART2_REG_BASE          0x11042000
#define UART3_REG_BASE          0x11043000
#define UART4_REG_BASE          0x11044000
#define UART6_REG_BASE          0x11046000
#define UART5_REG_BASE          0x11045000
#define UART7_REG_BASE          0x11047000

#define UART0_DR    (UART0_REG_BASE + 0x0)
#define UART1_DR    (UART1_REG_BASE + 0x0)
#define UART2_DR    (UART2_REG_BASE + 0x0)
#define UART3_DR    (UART3_REG_BASE + 0x0)
#define UART4_DR    (UART4_REG_BASE + 0x0)
#define UART5_DR    (UART5_REG_BASE + 0x0)
#define UART6_DR    (UART6_REG_BASE + 0x0)
#define UART7_DR    (UART7_REG_BASE + 0x0)

#define I2C0_REG_BASE             0x11060000
#define I2C1_REG_BASE             0x11061000

#define I2C0_TX_FIFO   (I2C0_REG_BASE + 0x20)
#define I2C0_RX_FIFO   (I2C0_REG_BASE + 0x24)

#define I2C1_TX_FIFO   (I2C1_REG_BASE + 0x20)
#define I2C1_RX_FIFO   (I2C1_REG_BASE + 0x24)

#define EDMAC_TX 1
#define EDMAC_RX 0

edmac_peripheral  g_peripheral[EDMAC_MAX_PERIPHERALS] = {
	{0, I2C0_RX_FIFO, DMAC_HOST1, (0x40000004), PERI_8BIT_MODE, 0},
	{1, I2C0_TX_FIFO, DMAC_HOST1, (0x80000004), PERI_8BIT_MODE, 0},
	{2, I2C1_RX_FIFO, DMAC_HOST1, (0x40000004), PERI_8BIT_MODE, 0},
	{3, I2C1_TX_FIFO, DMAC_HOST1, (0x80000004), PERI_8BIT_MODE, 0},
};
#endif
