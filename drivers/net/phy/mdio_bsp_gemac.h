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

#ifndef __MDIO_BSP_GEMAC_H__
#define  __MDIO_BSP_GEMAC_H__

#if defined(CONFIG_ARCH_SS528V100) || defined(CONFIG_ARCH_SS625V100)
int bsp_gemac_pinctrl_config(struct platform_device *pdev);
#else
static inline int bsp_gemac_pinctrl_config(struct platform_device *pdev)
{
	return 0;
}
#endif

#endif /* __MDIO_BSP_GEMAC_H__ */
