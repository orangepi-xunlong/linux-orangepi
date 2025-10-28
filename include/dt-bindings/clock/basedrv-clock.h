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

#ifndef __DT_BINDINGS_UPS_CLOCK_H
#define __DT_BINDINGS_UPS_CLOCK_H

#define PERI_CRG3664_USB30_CTRL0  0x0000
#define PERI_CRG3672_USB30_CTRL1  0x0004
#define PERI_CRG3632_USB2_PHY0    0x0008
#define PERI_CRG3640_USB2_PHY1    0x000C
#define PERI_CRG3665_COMBPHY0_CLK 0x0010
#define PERI_CRG3673_COMBPHY1_CLK 0x0014

#define CLK_MAX 0x0800

#endif /* __DT_BINDINGS_UPS_CLOCK_H */
