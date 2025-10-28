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

#ifndef _DRIVERS_MMC_SDHCI_TIANHE_H
#define _DRIVERS_MMC_SDHCI_TIANHE_H

/* Host controller CRG */
#define EMMC_CRG_CLK_OFS    0x6A8
#define SDIO0_CRG_CLK_OFS   0x6BC
#define SDIO1_CRG_CLK_OFS   0x6D0
#define EMMC_DLL_RST_OFS    EMMC_CRG_CLK_OFS
#define SDIO0_DLL_RST_OFS   SDIO0_CRG_CLK_OFS
#define SDIO1_DLL_RST_OFS   SDIO1_CRG_CLK_OFS
#define CRG_SRST_REQ        BIT(27)
#define CRG_CKEN            BIT(28)
#define CRG_AHB_CKEN        BIT(21)
#define CRG_CLK_EN_MASK     (CRG_CKEN | CRG_AHB_CKEN)
#define CRG_DLL_SRST_REQ    BIT(29)

#define EMMC_DRV_DLL_OFS    0x6B0
#define SDIO0_DRV_DLL_OFS   0x6C4
#define SDIO1_DRV_DLL_OFS   0x6D8
#define CRG_DRV_PHASE_SHIFT 24
#define CRG_DRV_PHASE_MASK  (0x1F << CRG_DRV_PHASE_SHIFT)

#define EMMC_DLL_STA_OFS    0x6B8
#define SDIO0_DLL_STA_OFS   0x6CC
#define SDIO1_DLL_STA_OFS   0x6E0
#define CRG_P4_DLL_LOCKED   BIT(7)
#define CRG_DS_DLL_READY    BIT(1)
#define CRG_SAM_DLL_READY   BIT(0)

#define DRV_STR_SHIFT       4
#define DRV_STR_MASK_IO     (0x7 << DRV_STR_SHIFT)
#define DRV_STR_MASK_GPIO   (0xf << DRV_STR_SHIFT)
#define SR_STR_SHIFT        8
#define SR_STR_MASK_GPIO    (0x1 << SR_STR_SHIFT)

#define REG_PERI_START_MODE 0x00A10100
#define START_MODE_SHIFT    9
#define START_MODE_MASK     (0x7 << START_MODE_SHIFT)
#define START_MODE_EMMC     (0x2 << START_MODE_SHIFT)
#define START_MODE_EMMC_PHY (0x3 << START_MODE_SHIFT)

/* EMMC IO register offset */
#define EMMC_DQS_IO_OFS     0x28
#define EMMC_CLK_IO_OFS     0x20
#define EMMC_CMD_IO_OFS     0x24
#define EMMC_D0_IO_OFS      0x8
#define EMMC_D1_IO_OFS      0x10
#define EMMC_D2_IO_OFS      0x18
#define EMMC_D3_IO_OFS      0x0
#define EMMC_D4_IO_OFS      0x4
#define EMMC_D5_IO_OFS      0xC
#define EMMC_D6_IO_OFS      0x14
#define EMMC_D7_IO_OFS      0x1C
#define EMMC_RSTN_IO_OFS    0x2C

/* EMMC GPIO register offset */
#define EMMC_GPIO_MAX_FREQ  150000000
#define EMMC_DQS_GPIO_OFS   0x8C
#define EMMC_CLK_GPIO_OFS   0x7C
#define EMMC_CMD_GPIO_OFS   0x84
#define EMMC_D0_GPIO_OFS    0x64
#define EMMC_D1_GPIO_OFS    0x6C
#define EMMC_D2_GPIO_OFS    0x74
#define EMMC_D3_GPIO_OFS    0x5C
#define EMMC_D4_GPIO_OFS    0x60
#define EMMC_D5_GPIO_OFS    0x68
#define EMMC_D6_GPIO_OFS    0x70
#define EMMC_D7_GPIO_OFS    0x78
#define EMMC_RSTN_GPIO_OFS  0x88

/* SDIO0(SD card) IO register offset */
#define SDIO0_CLK_OFS   0xAB4
#define SDIO0_CMD_OFS   0xAB8
#define SDIO0_D0_OFS    0xAB0
#define SDIO0_D1_OFS    0xAAC
#define SDIO0_D2_OFS    0xAC0
#define SDIO0_D3_OFS    0xABC

/* SDIO1(SDIO wifi) IO register offset */
#define SDIO1_CLK_OFS   0x540
#define SDIO1_CMD_OFS   0x544
#define SDIO1_D0_OFS    0x53C
#define SDIO1_D1_OFS    0x538
#define SDIO1_D2_OFS    0x54C
#define SDIO1_D3_OFS    0x548

/* High speed IO PHY */
#define REG_BASE_EMMC_PHY           0x01720000
#define EMMC_ZQ_CTRL_PHY_ADDR       (REG_BASE_EMMC_PHY + 0x4)

/* only used for sdio0 power switch */
#define SDIO0_VOLT_SW_PHY_ADDR       0x00A10A80

#endif
