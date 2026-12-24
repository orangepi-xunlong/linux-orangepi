// SPDX-License-Identifier: GPL-2.0-only
/*
 * Allwinner A733 (sun60i) Cadence Combo PHY 0 for USB3 and DisplayPort
 *
 * Copyright (c) 2026 Alastair D'Silva <alastair@d-silva.org>
 */

#include <dt-bindings/phy/phy.h>
#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/cleanup.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/phy/phy.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/reset.h>
#include <linux/usb/typec_dp.h>
#include <linux/usb/typec_mux.h>

/* SerDes syscon offsets (0x06c00000) */
#define SERDES_PCIE_BGR				0x0004
#define   SERDES_PCIE_GATING			GENMASK(18, 16)
#define   SERDES_PCIE_RST			GENMASK(3, 0)
#define SERDES_USB3P1_BGR			0x0008
#define   USB3P1_ONLY_UTMI_CLK_SEL		BIT(21)
#define   USB3P1_ONLY_PIPE_CLK_SEL		BIT(20)
#define   USB3P1_ACLK_EN			BIT(17)
#define   USB3P1_HCLK_EN			BIT(16)
#define   USB3P1_USB2P0_PHY_RSTN		BIT(4)
#define   USB3P1_BGR_RST_MASK			(BIT(5) | BIT(1) | BIT(0))
#define SERDES_DBG_CTL				0x00f0
#define   SERDES_DISABLE_COMBO0_AUTOGATING	BIT(28)
#define   SERDES_DISABLE_COMBO1_AUTOGATING	BIT(29)

#define SERDES_COMB0_TOP			0x1000
#define SERDES_COMB0_LINK_CTRL0			(SERDES_COMB0_TOP + 0x0000)
#define   PHY0_TYPEC_CONN_DIR			BIT(12)
#define   PHY0_DP_LINK_RESET_N_SOFT		BIT(8)
#define   PHY0_PIPE_LINK_RESET_N_SOFT		BIT(4)
#define   PHY0_RESET_N				BIT(0)
#define SERDES_COMB0_LINK_CTRL1			(SERDES_COMB0_TOP + 0x0004)
#define   PHY0_PMA_CMN_PLL1_REFCLK_SEL		BIT(24)
#define   PHY0_PMA_CMN_PLL0_REFCLK_SEL		BIT(20)
#define   PHY0_PMA_CMN_REFCLK_DIG_SEL		BIT(0)
#define SERDES_COMB0_LINK_CTRL2			(SERDES_COMB0_TOP + 0x0008)
#define   PHY0_IDDQ_EN_SEL			BIT(1)
#define   PHY0_IDDQ_EN_SOFT			BIT(0)
#define SERDES_COMB0_LINK_CTRL3			(SERDES_COMB0_TOP + 0x000c)
#define   PHY0_PMA_XCVR_POWER_STATE_REQ_MASK	GENMASK(9, 4)
#define   PHY0_PMA_XCVR_POWER_STATE_REQ_LN(n)	\
	FIELD_PREP(PHY0_PMA_XCVR_POWER_STATE_REQ_MASK, (n))
#define   PHY0_PMA_XCVR_PLLCLK_EN_LN		BIT(0)
#define SERDES_COMB0_LINK_STUS0			(SERDES_COMB0_TOP + 0x0900)
#define   PHY0_PMA_CMN_READY			BIT(0)
#define   PHY0_DP_PLL_READY			BIT(4)
#define   PHY0_DP_POWER_STATE_ACK		GENMASK(13, 8)

#define SERDES_AUX_CTRL0			0x1e00
#define SERDES_AUX_CTRL1			0x1e04
#define SERDES_AUX_CTRL2			0x1e08
#define   SERDES_AUX_BIAS_MASK			(GENMASK(27, 24) | GENMASK(21, 20) | \
						 GENMASK(17, 16) | GENMASK(13, 12))
#define   SERDES_AUX_BIAS_VALUE			((3 << 24) | (3 << 20) | (3 << 16) | BIT(12))
#define   SERDES_AUX_ENABLE			BIT(8)
#define   SERDES_AUX_TX				BIT(9)
#define   SERDES_AUX_BG_DECAP_ENABLE		(BIT(5) | BIT(4) | BIT(0))

#define SERDES_TOP_COMBO			0x6000
#define SERDES_TOP_ISOLATION_CTRL		(SERDES_TOP_COMBO + 0x0004)
#define   SERDES_TOP_ISO_USB3_MASK		0x0ff1
#define SERDES_USB3P1_PIPE_CLK_MAP_CTRL		(SERDES_TOP_COMBO + 0x0100)
#define SERDES_USB3P1_PIPE_RXD_MAP_CTRL		(SERDES_TOP_COMBO + 0x0104)
#define   USB3P1_PIPE_MAP_MASK			GENMASK(3, 0)
#define SERDES_TOP_PIPE_MAP			(SERDES_TOP_COMBO + 0x0c24)
#define   SERDES_TOP_PIPE_MAP_MASK		GENMASK(15, 0)
#define SERDES_TOP_COMBO0_SEL			(SERDES_TOP_COMBO + 0x0c40)
#define   SERDES_TOP_COMBO0_SEL_MASK		GENMASK(3, 0)
#define SERDES_COMB1_PIPE			(SERDES_TOP_COMBO + 0x0c44)
#define   SERDES_COMB1_PIPE_MASK		GENMASK(3, 0)
#define   SERDES_COMB1_PIPE_PCIE		0x1

#define COMB0_PMA_CMN_CTRL			0xc008
#define   COMB0_PMA_CMN_CTRL_RST_MASK		GENMASK(11, 8)

struct sun60i_combophy;

struct sun60i_combophy_cfg {
	u32 supported_type;
	unsigned long serdes_rate;
	int (*init)(struct sun60i_combophy *cphy);
	int (*exit)(struct sun60i_combophy *cphy);
};

struct sun60i_combophy {
	struct device *dev;
	void __iomem *base;
	struct regmap *syscon;
	struct clk_bulk_data clks[4];
	int num_clks;
	struct reset_control *reset;
	struct regulator *supply;
	struct phy *phy;
	struct phy *dp_phy;
	struct gpio_desc *sbu1_bias;
	struct gpio_desc *sbu2_bias;
	struct mutex lock; /* serializes PHY init, exit, and orientation switches */
	struct typec_switch_dev *sw;
	struct typec_mux_dev *mux;
	enum typec_orientation orientation;
	bool initialized;
	bool dp_initialized;
	bool dp_ssc;
	u8 dp_lanes;
	u8 dp_polarity;
	unsigned int dp_rate;
	const struct sun60i_combophy_cfg *cfg;
};

enum sun60i_combophy_clk_id {
	SUN60I_COMBOPHY_CLK_SERDES,
	SUN60I_COMBOPHY_CLK_AHB,
	SUN60I_COMBOPHY_CLK_MBUS,
	SUN60I_COMBOPHY_CLK_REF,
};

static const char * const sun60i_combophy_clks[] = {
	[SUN60I_COMBOPHY_CLK_SERDES] = "serdes",
	[SUN60I_COMBOPHY_CLK_AHB] = "ahb",
	[SUN60I_COMBOPHY_CLK_MBUS] = "mbus",
	[SUN60I_COMBOPHY_CLK_REF] = "ref",
};

struct sun60i_combophy_reg {
	u16 offset;
	u16 val;
};

#include "phy-sun60i-combophy0-dp-tuning.h"

/*
 * Vendor BSP Cadence Torrent USB3 PHY tuning sequence:
 * CMN PLL0/1 configuration, lane Tx/Rx equalization, and PMA isolation.
 */
/* Cadence Torrent PHY register offsets */
#define TX_LANE(ln, reg)		(0x4000 + ((ln) << 9) + (reg))
#define RX_LANE(ln, reg)		(0x8000 + ((ln) << 9) + (reg))

#define CMN_SSM_BIAS_TMR                0x0022
#define CMN_PLLSM0_PLLPRE_TMR           0x002a
#define CMN_PLLSM0_PLLLOCK_TMR          0x002c
#define CMN_PLLSM1_PLLPRE_TMR           0x0032
#define CMN_PLLSM1_PLLLOCK_TMR          0x0034
#define CMN_CDIAG_CDB_PWRI_OVRD         0x0041
#define CMN_CDIAG_XCVRC_PWRI_OVRD       0x0047
#define CMN_BGCAL_INIT_TMR              0x0064
#define CMN_BGCAL_ITER_TMR              0x0065
#define CMN_IBCAL_INIT_TMR              0x0074
#define CMN_PLL0_VCOCAL_TCTRL           0x0082
#define CMN_PLL0_VCOCAL_INIT_TMR        0x0084
#define CMN_PLL0_VCOCAL_ITER_TMR        0x0085
#define CMN_PLL0_VCOCAL_REFTIM_START    0x0086
#define CMN_PLL0_VCOCAL_PLLCNT_START    0x0088
#define CMN_PLL0_INTDIV_M0              0x0090
#define CMN_PLL0_FRACDIVL_M0            0x0091
#define CMN_PLL0_FRACDIVH_M0            0x0092
#define CMN_PLL0_HIGH_THR_M0            0x0093
#define CMN_PLL0_DSM_DIAG_M0            0x0094
#define CMN_PLL0_SS_CTRL1_M0            0x0098
#define CMN_PLL0_SS_CTRL2_M0            0x0099
#define CMN_PLL0_SS_CTRL3_M0            0x009a
#define CMN_PLL0_SS_CTRL4_M0            0x009b
#define CMN_PLL0_LOCK_REFCNT_START      0x009c
#define CMN_PLL0_LOCK_PLLCNT_START      0x009e
#define CMN_PLL0_LOCK_PLLCNT_THR        0x009f
#define CMN_PLL1_VCOCAL_TCTRL           0x00c2
#define CMN_PLL1_VCOCAL_INIT_TMR        0x00c4
#define CMN_PLL1_VCOCAL_ITER_TMR        0x00c5
#define CMN_PLL1_VCOCAL_REFTIM_START    0x00c6
#define CMN_PLL1_VCOCAL_PLLCNT_START    0x00c8
#define CMN_PLL1_INTDIV_M0              0x00d0
#define CMN_PLL1_FRACDIVL_M0            0x00d1
#define CMN_PLL1_FRACDIVH_M0            0x00d2
#define CMN_PLL1_HIGH_THR_M0            0x00d3
#define CMN_PLL1_DSM_DIAG_M0            0x00d4
#define CMN_PLL1_SS_CTRL1_M0            0x00d8
#define CMN_PLL1_SS_CTRL2_M0            0x00d9
#define CMN_PLL1_SS_CTRL3_M0            0x00da
#define CMN_PLL1_SS_CTRL4_M0            0x00db
#define CMN_PLL1_LOCK_REFCNT_START      0x00dc
#define CMN_PLL1_LOCK_PLLCNT_START      0x00de
#define CMN_PLL1_LOCK_PLLCNT_THR        0x00df
#define CMN_TXPUCAL_TUNE                0x0103
#define CMN_TXPUCAL_INIT_TMR            0x0104
#define CMN_TXPUCAL_ITER_TMR            0x0105
#define CMN_TXPDCAL_TUNE                0x010b
#define CMN_TXPDCAL_INIT_TMR            0x010c
#define CMN_TXPDCAL_ITER_TMR            0x010d
#define CMN_RXCAL_INIT_TMR              0x0114
#define CMN_RXCAL_ITER_TMR              0x0115
#define CMN_SD_CAL_INIT_TMR             0x0124
#define CMN_SD_CAL_ITER_TMR             0x0125
#define CMN_SD_CAL_REFTIM_START         0x0126
#define CMN_SD_CAL_PLLCNT_START         0x0128
#define CMN_PDIAG_PLL0_CTRL_M0          0x01a0
#define CMN_PDIAG_PLL0_CLK_SEL_M0       0x01a1
#define CMN_PDIAG_PLL0_CP_PADJ_M0       0x01a4
#define CMN_PDIAG_PLL0_CP_IADJ_M0       0x01a5
#define CMN_PDIAG_PLL0_FILT_PADJ_M0     0x01a6
#define CMN_PDIAG_PLL1_CTRL_M0          0x01c0
#define CMN_PDIAG_PLL1_CLK_SEL_M0       0x01c1
#define CMN_PDIAG_PLL1_CP_PADJ_M0       0x01c4
#define CMN_PDIAG_PLL1_CP_IADJ_M0       0x01c5
#define CMN_PDIAG_PLL1_FILT_PADJ_M0     0x01c6

#define TX_TXCC_CTRL                    0x0040
#define TX_TXCC_CPOST_MULT_01           0x004d
#define XCVR_DIAG_PLLDRC_CTRL           0x00e5
#define XCVR_DIAG_HSCLK_SEL             0x00e6
#define XCVR_DIAG_HSCLK_DIV             0x00e7
#define XCVR_DIAG_BIDI_CTRL             0x00ea
#define XCVR_DIAG_PSC_OVRD              0x00eb
#define TX_PSC_A0                       0x0100
#define TX_PSC_A1                       0x0101
#define TX_PSC_A2                       0x0102
#define TX_PSC_A3                       0x0103
#define TX_RCVDET_ST_TMR                0x0123

#define RX_PSC_A0                       0x0000
#define RX_PSC_A1                       0x0001
#define RX_PSC_A2                       0x0002
#define RX_PSC_A3                       0x0003
#define RX_SDCAL0_INIT_TMR              0x0044
#define RX_SDCAL0_ITER_TMR              0x0045
#define RX_SDCAL1_INIT_TMR              0x004c
#define RX_SDCAL1_ITER_TMR              0x004d
#define RX_CDRLF_CNFG                   0x0080
#define RX_CDRLF_CNFG3                  0x0082
#define RX_SIGDET_HL_FILT_TMR           0x0090
#define RX_REE_GCSM1_CTRL               0x0108
#define RX_REE_ATTEN_THR                0x0149
#define RX_REE_TAP1_CLIP                0x0171
#define RX_REE_TAP2TON_CLIP             0x0172
#define RX_REE_SMGM_CTRL1               0x0177
#define RX_REE_SMGM_CTRL2               0x0178
#define RX_DIAG_DFE_AMP_TUNE_2          0x01e2
#define RX_DIAG_DFE_AMP_TUNE_3          0x01e3
#define RX_DIAG_NQST_CTRL               0x01e5
#define RX_DIAG_SIGDET_TUNE             0x01e8
#define RX_DIAG_PI_RATE                 0x01f4
#define RX_DIAG_PI_CAP                  0x01f5
#define RX_DIAG_ACYA                    0x01ff

#define PHY_PMA_ISOLATION_CTRL          0xc010
#define PHY_PMA_ISOLATION_DATA0         0xc011
#define PHY_PMA_ISOLATION_DATA1         0xc018
#define PHY_PMA_ISOLATION_DATA2         0xc01a
#define PHY_PMA_ISOLATION_DATA3         0xc01b
#define PHY_PCS_PLL_RAW_CTRL            0xe003

static const struct sun60i_combophy_reg sun60i_combophy0_usb3_regs[] = {
	{ CMN_SSM_BIAS_TMR, 0x001a },
	{ CMN_PLLSM0_PLLPRE_TMR, 0x0034 },
	{ CMN_PLLSM0_PLLLOCK_TMR, 0x00da },
	{ CMN_PLLSM1_PLLPRE_TMR, 0x0034 },
	{ CMN_PLLSM1_PLLLOCK_TMR, 0x00da },
	{ CMN_BGCAL_INIT_TMR, 0x0082 },
	{ CMN_BGCAL_ITER_TMR, 0x0082 },
	{ CMN_IBCAL_INIT_TMR, 0x001a },
	{ CMN_TXPUCAL_INIT_TMR, 0x0020 },
	{ CMN_TXPUCAL_ITER_TMR, 0x0007 },
	{ CMN_TXPDCAL_INIT_TMR, 0x0020 },
	{ CMN_TXPDCAL_ITER_TMR, 0x0007 },
	{ CMN_RXCAL_INIT_TMR, 0x030c },
	{ CMN_RXCAL_ITER_TMR, 0x0007 },
	{ CMN_SD_CAL_INIT_TMR, 0x0007 },
	{ CMN_SD_CAL_ITER_TMR, 0x0003 },
	{ CMN_SD_CAL_REFTIM_START, 0x000f },
	{ CMN_SD_CAL_PLLCNT_START, 0x0132 },
	{ RX_LANE(0, RX_SDCAL0_INIT_TMR), 0x001a },
	{ RX_LANE(1, RX_SDCAL0_INIT_TMR), 0x001a },
	{ RX_LANE(2, RX_SDCAL0_INIT_TMR), 0x001a },
	{ RX_LANE(3, RX_SDCAL0_INIT_TMR), 0x001a },
	{ RX_LANE(0, RX_SDCAL0_ITER_TMR), 0x0082 },
	{ RX_LANE(1, RX_SDCAL0_ITER_TMR), 0x0082 },
	{ RX_LANE(2, RX_SDCAL0_ITER_TMR), 0x0082 },
	{ RX_LANE(3, RX_SDCAL0_ITER_TMR), 0x0082 },
	{ RX_LANE(0, RX_SDCAL1_INIT_TMR), 0x001a },
	{ RX_LANE(1, RX_SDCAL1_INIT_TMR), 0x001a },
	{ RX_LANE(2, RX_SDCAL1_INIT_TMR), 0x001a },
	{ RX_LANE(3, RX_SDCAL1_INIT_TMR), 0x001a },
	{ RX_LANE(0, RX_SDCAL1_ITER_TMR), 0x0082 },
	{ RX_LANE(1, RX_SDCAL1_ITER_TMR), 0x0082 },
	{ RX_LANE(2, RX_SDCAL1_ITER_TMR), 0x0082 },
	{ RX_LANE(3, RX_SDCAL1_ITER_TMR), 0x0082 },
	{ TX_LANE(0, TX_RCVDET_ST_TMR), 0x0a28 },
	{ TX_LANE(1, TX_RCVDET_ST_TMR), 0x0a28 },
	{ TX_LANE(2, TX_RCVDET_ST_TMR), 0x0a28 },
	{ TX_LANE(3, TX_RCVDET_ST_TMR), 0x0a28 },
	{ CMN_PDIAG_PLL0_CLK_SEL_M0, 0x8600 },
	{ CMN_PDIAG_PLL1_CLK_SEL_M0, 0x0701 },
	{ TX_LANE(2, XCVR_DIAG_PLLDRC_CTRL), 0x0012 },
	{ TX_LANE(3, XCVR_DIAG_PLLDRC_CTRL), 0x0012 },
	{ TX_LANE(0, XCVR_DIAG_HSCLK_SEL), 0x0000 },
	{ TX_LANE(1, XCVR_DIAG_HSCLK_SEL), 0x0000 },
	{ TX_LANE(0, XCVR_DIAG_HSCLK_DIV), 0x0001 },
	{ TX_LANE(1, XCVR_DIAG_HSCLK_DIV), 0x0001 },
	{ TX_LANE(0, XCVR_DIAG_PLLDRC_CTRL), 0x0012 },
	{ TX_LANE(1, XCVR_DIAG_PLLDRC_CTRL), 0x0012 },
	{ TX_LANE(0, XCVR_DIAG_PLLDRC_CTRL), 0x0041 },
	{ TX_LANE(1, XCVR_DIAG_PLLDRC_CTRL), 0x0041 },
	{ TX_LANE(2, XCVR_DIAG_HSCLK_SEL), 0x0001 },
	{ TX_LANE(3, XCVR_DIAG_HSCLK_SEL), 0x0001 },
	{ TX_LANE(2, XCVR_DIAG_HSCLK_DIV), 0x0001 },
	{ TX_LANE(3, XCVR_DIAG_HSCLK_DIV), 0x0001 },
	{ TX_LANE(2, XCVR_DIAG_PLLDRC_CTRL), 0x0019 },
	{ TX_LANE(3, XCVR_DIAG_PLLDRC_CTRL), 0x0019 },
	{ CMN_PLL0_DSM_DIAG_M0, 0x0004 },
	{ CMN_PLL1_DSM_DIAG_M0, 0x0004 },
	{ CMN_PDIAG_PLL0_CP_PADJ_M0, 0x0509 },
	{ CMN_PDIAG_PLL1_CP_PADJ_M0, 0x0509 },
	{ CMN_PDIAG_PLL0_CP_IADJ_M0, 0x0f00 },
	{ CMN_PDIAG_PLL1_CP_IADJ_M0, 0x0f00 },
	{ CMN_PDIAG_PLL0_FILT_PADJ_M0, 0x0f08 },
	{ CMN_PDIAG_PLL1_FILT_PADJ_M0, 0x0f08 },
	{ CMN_PLL0_INTDIV_M0, 0x0180 },
	{ CMN_PLL1_INTDIV_M0, 0x019f },
	{ CMN_PLL0_FRACDIVL_M0, 0x9d8a },
	{ CMN_PLL1_FRACDIVL_M0, 0x6276 },
	{ CMN_PLL0_FRACDIVH_M0, 0x0002 },
	{ CMN_PLL1_FRACDIVH_M0, 0x0002 },
	{ CMN_PLL0_HIGH_THR_M0, 0x0102 },
	{ CMN_PLL1_HIGH_THR_M0, 0x0116 },
	{ CMN_PDIAG_PLL0_CTRL_M0, 0x0002 },
	{ CMN_PDIAG_PLL1_CTRL_M0, 0x0002 },
	{ CMN_PLL0_SS_CTRL1_M0, 0x0001 },
	{ CMN_PLL1_SS_CTRL1_M0, 0x0002 },
	{ CMN_PLL0_SS_CTRL2_M0, 0x045f },
	{ CMN_PLL1_SS_CTRL2_M0, 0x04c4 },
	{ CMN_PLL0_SS_CTRL3_M0, 0x006b },
	{ CMN_PLL1_SS_CTRL3_M0, 0x006a },
	{ CMN_PLL0_SS_CTRL4_M0, 0x0004 },
	{ CMN_PLL1_SS_CTRL4_M0, 0x0004 },
	{ CMN_PLL0_VCOCAL_INIT_TMR, 0x0104 },
	{ CMN_PLL1_VCOCAL_INIT_TMR, 0x0104 },
	{ CMN_PLL0_VCOCAL_ITER_TMR, 0x0005 },
	{ CMN_PLL1_VCOCAL_ITER_TMR, 0x0005 },
	{ CMN_PLL0_VCOCAL_REFTIM_START, 0x0337 },
	{ CMN_PLL1_VCOCAL_REFTIM_START, 0x0337 },
	{ CMN_PLL0_VCOCAL_PLLCNT_START, 0x0335 },
	{ CMN_PLL1_VCOCAL_PLLCNT_START, 0x0335 },
	{ CMN_PLL0_VCOCAL_TCTRL, 0x0003 },
	{ CMN_PLL1_VCOCAL_TCTRL, 0x0003 },
	{ CMN_PLL0_LOCK_REFCNT_START, 0x00cf },
	{ CMN_PLL1_LOCK_REFCNT_START, 0x00cf },
	{ CMN_PLL0_LOCK_PLLCNT_START, 0x00ce },
	{ CMN_PLL1_LOCK_PLLCNT_START, 0x00ce },
	{ CMN_PLL0_LOCK_PLLCNT_THR, 0x0005 },
	{ CMN_PLL1_LOCK_PLLCNT_THR, 0x0005 },
	{ PHY_PMA_ISOLATION_CTRL, 0x5100 },
	{ PHY_PMA_ISOLATION_DATA0, 0x0100 },
	{ PHY_PMA_ISOLATION_DATA1, 0x0a0a },
	{ PHY_PMA_ISOLATION_DATA2, 0x1000 },
	{ PHY_PMA_ISOLATION_DATA3, 0x0010 },
	{ CMN_CDIAG_CDB_PWRI_OVRD, 0x8200 },
	{ CMN_CDIAG_XCVRC_PWRI_OVRD, 0x8200 },
};

static void sun60i_combophy0_usb3_write(struct sun60i_combophy *cphy,
					u16 offset, u16 val)
{
	writew(val, cphy->base + (offset << 1));
}

static void sun60i_combophy0_usb3_config_lanes(struct sun60i_combophy *cphy,
					       unsigned int tx_lane,
					       unsigned int rx_lane,
					       bool active)
{
	sun60i_combophy0_usb3_write(cphy, TX_LANE(tx_lane, TX_PSC_A0),
				    active ? 0x02ff : 0x00ff);
	sun60i_combophy0_usb3_write(cphy, TX_LANE(tx_lane, TX_PSC_A1),
				    active ? 0x06af : 0x04af);
	sun60i_combophy0_usb3_write(cphy, TX_LANE(tx_lane, TX_PSC_A2),
				    active ? 0x06ae : 0x04ae);
	sun60i_combophy0_usb3_write(cphy, TX_LANE(tx_lane, TX_PSC_A3),
				    active ? 0x06ae : 0x04ae);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_PSC_A0),
				    active ? 0x0d1d : 0x091d);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_PSC_A1),
				    active ? 0x0d1d : 0x091d);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_PSC_A2),
				    active ? 0x0d00 : 0x0900);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_PSC_A3),
				    active ? 0x0500 : 0x0000);
	sun60i_combophy0_usb3_write(cphy, TX_LANE(tx_lane, TX_TXCC_CTRL),
				    active ? 0x2a82 : 0x2a84);
	sun60i_combophy0_usb3_write(cphy, TX_LANE(tx_lane, TX_TXCC_CPOST_MULT_01),
				    active ? 0x0014 : 0x0011);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_SIGDET_HL_FILT_TMR),
				    active ? 0x0013 : 0x000c);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_REE_GCSM1_CTRL),
				    active ? 0x0000 : 0x0009);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_REE_ATTEN_THR),
				    0x0c02);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_REE_SMGM_CTRL1),
				    active ? 0x0330 : 0x06f6);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_REE_SMGM_CTRL2),
				    active ? 0x0300 : 0x4606);
	sun60i_combophy0_usb3_write(cphy, TX_LANE(rx_lane, XCVR_DIAG_PSC_OVRD),
				    active ? 0x0003 : 0x0006);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_REE_TAP1_CLIP),
				    active ? 0x0019 : 0x0519);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_REE_TAP2TON_CLIP),
				    active ? 0x0019 : 0x0519);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_DIAG_SIGDET_TUNE),
				    active ? 0x1004 : 0x1002);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_DIAG_NQST_CTRL),
				    active ? 0x00f9 : 0x0b98);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_DIAG_DFE_AMP_TUNE_2),
				    0x0c01);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_DIAG_DFE_AMP_TUNE_3),
				    active ? 0x0002 : 0x0000);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_DIAG_PI_CAP),
				    0x0000);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_DIAG_PI_RATE),
				    active ? 0x0031 : 0x0311);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_DIAG_ACYA),
				    active ? 0x0001 : 0x0000);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(tx_lane, RX_DIAG_ACYA),
				    active ? 0x0002 : 0x0000);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_CDRLF_CNFG),
				    active ? 0x018c : 0x010a);
	sun60i_combophy0_usb3_write(cphy, RX_LANE(rx_lane, RX_CDRLF_CNFG3),
				    0x0003);
	sun60i_combophy0_usb3_write(cphy, TX_LANE(tx_lane, XCVR_DIAG_BIDI_CTRL),
				    active ? 0x000f : 0x00ff);
	sun60i_combophy0_usb3_write(cphy, TX_LANE(rx_lane, XCVR_DIAG_BIDI_CTRL),
				    active ? 0x00f0 : 0x00ff);
}

static int sun60i_combophy0_usb3_apply_orientation(struct sun60i_combophy *cphy)
{
	bool reverse = cphy->orientation == TYPEC_ORIENTATION_REVERSE;
	u32 val;
	u16 reg16;
	int ret;

	regmap_update_bits(cphy->syscon, SERDES_COMB0_LINK_CTRL0,
			   PHY0_RESET_N | PHY0_TYPEC_CONN_DIR,
			   reverse ? PHY0_TYPEC_CONN_DIR : 0);

	if (reverse) {
		sun60i_combophy0_usb3_config_lanes(cphy, 0, 1, false);
		sun60i_combophy0_usb3_config_lanes(cphy, 3, 2, true);
	} else {
		sun60i_combophy0_usb3_config_lanes(cphy, 3, 2, false);
		sun60i_combophy0_usb3_config_lanes(cphy, 0, 1, true);
	}

	sun60i_combophy0_usb3_write(cphy, PHY_PCS_PLL_RAW_CTRL, 0x0003);
	sun60i_combophy0_usb3_write(cphy, CMN_TXPUCAL_TUNE, 0x007f);
	sun60i_combophy0_usb3_write(cphy, CMN_TXPDCAL_TUNE, 0x007f);

	usleep_range(1000, 1500);
	/* Release DP soft reset alongside PIPE reset to unblock PMA ready. */
	regmap_set_bits(cphy->syscon, SERDES_COMB0_LINK_CTRL0,
			PHY0_DP_LINK_RESET_N_SOFT |
			PHY0_RESET_N | PHY0_PIPE_LINK_RESET_N_SOFT);
	usleep_range(1000, 1500);

	regmap_set_bits(cphy->syscon, SERDES_COMB0_LINK_CTRL3,
			PHY0_PMA_XCVR_PLLCLK_EN_LN |
			PHY0_PMA_XCVR_POWER_STATE_REQ_LN(1));

	ret = regmap_read(cphy->syscon, SERDES_COMB0_LINK_STUS0, &val);
	if (ret)
		return ret;

	if (!(val & PHY0_PMA_CMN_READY)) {
		/* Clear PMA common reset bits if PMA is not ready yet. */
		usleep_range(10000, 12000);
		reg16 = readw(cphy->base + (COMB0_PMA_CMN_CTRL << 1));
		reg16 &= ~COMB0_PMA_CMN_CTRL_RST_MASK;
		writew(reg16, cphy->base + (COMB0_PMA_CMN_CTRL << 1));

		ret = regmap_read_poll_timeout(cphy->syscon,
					       SERDES_COMB0_LINK_STUS0, val,
					       val & PHY0_PMA_CMN_READY,
					       50, 50000);
		if (ret) {
			dev_err(cphy->dev, "combo0 PMA common ready timeout\n");
			return ret;
		}
	}

	return 0;
}

static int sun60i_combophy0_usb3_init(struct sun60i_combophy *cphy)
{
	int i, ret;
	u32 mask;

	/* Keep CCU PIPE and UTMI clocks selected until controller resets finish. */
	mask = USB3P1_ONLY_UTMI_CLK_SEL | USB3P1_ONLY_PIPE_CLK_SEL |
	       USB3P1_ACLK_EN | USB3P1_HCLK_EN | USB3P1_BGR_RST_MASK;
	ret = regmap_update_bits(cphy->syscon, SERDES_USB3P1_BGR,
				 mask | USB3P1_USB2P0_PHY_RSTN, mask);
	if (ret)
		return ret;

	/*
	 * DWC3 initializes its USB2 PHY first. Pulse its SerDes reset
	 * now that the USB2 PHY is out of SIDDQ and before the core reset.
	 */
	fsleep(100);
	ret = regmap_set_bits(cphy->syscon, SERDES_USB3P1_BGR, USB3P1_USB2P0_PHY_RSTN);
	if (ret)
		return ret;

	regmap_clear_bits(cphy->syscon, SERDES_DBG_CTL,
			  SERDES_DISABLE_COMBO0_AUTOGATING);
	regmap_set_bits(cphy->syscon, SERDES_TOP_ISOLATION_CTRL,
			SERDES_TOP_ISO_USB3_MASK);
	regmap_clear_bits(cphy->syscon, SERDES_USB3P1_PIPE_CLK_MAP_CTRL,
			  USB3P1_PIPE_MAP_MASK);
	regmap_clear_bits(cphy->syscon, SERDES_USB3P1_PIPE_RXD_MAP_CTRL,
			  USB3P1_PIPE_MAP_MASK);
	regmap_update_bits(cphy->syscon, SERDES_TOP_PIPE_MAP,
			   SERDES_TOP_PIPE_MAP_MASK, SERDES_TOP_PIPE_MAP_MASK);
	regmap_clear_bits(cphy->syscon, SERDES_TOP_COMBO0_SEL,
			  SERDES_TOP_COMBO0_SEL_MASK);

	regmap_clear_bits(cphy->syscon, SERDES_COMB0_LINK_CTRL2,
			  PHY0_IDDQ_EN_SEL | PHY0_IDDQ_EN_SOFT);
	regmap_set_bits(cphy->syscon, SERDES_COMB0_LINK_CTRL1,
			PHY0_PMA_CMN_PLL1_REFCLK_SEL |
			PHY0_PMA_CMN_PLL0_REFCLK_SEL |
			PHY0_PMA_CMN_REFCLK_DIG_SEL);

	for (i = 0; i < ARRAY_SIZE(sun60i_combophy0_usb3_regs); i++)
		sun60i_combophy0_usb3_write(cphy,
					    sun60i_combophy0_usb3_regs[i].offset,
					    sun60i_combophy0_usb3_regs[i].val);

	return sun60i_combophy0_usb3_apply_orientation(cphy);
}

static int sun60i_combophy_restore_usb3(struct sun60i_combophy *cphy)
{
	int ret;

	ret = sun60i_combophy0_usb3_init(cphy);
	if (ret)
		return ret;

	regmap_clear_bits(cphy->syscon, SERDES_USB3P1_BGR,
			  USB3P1_ONLY_UTMI_CLK_SEL | USB3P1_ONLY_PIPE_CLK_SEL |
			  USB3P1_BGR_RST_MASK);
	return 0;
}

static int sun60i_combophy0_exit(struct sun60i_combophy *cphy)
{
	regmap_clear_bits(cphy->syscon, SERDES_COMB0_LINK_CTRL3,
			  PHY0_PMA_XCVR_PLLCLK_EN_LN |
			  PHY0_PMA_XCVR_POWER_STATE_REQ_LN(0x3f));
	regmap_clear_bits(cphy->syscon, SERDES_COMB0_LINK_CTRL0,
			  PHY0_DP_LINK_RESET_N_SOFT |
			  PHY0_PIPE_LINK_RESET_N_SOFT | PHY0_RESET_N);
	regmap_set_bits(cphy->syscon, SERDES_COMB0_LINK_CTRL2,
			PHY0_IDDQ_EN_SEL | PHY0_IDDQ_EN_SOFT);
	return 0;
}

static const struct sun60i_combophy_cfg sun60i_combophy0_cfg = {
	.supported_type = PHY_TYPE_USB3,
	.serdes_rate = 100000000,
	.init = sun60i_combophy0_usb3_init,
	.exit = sun60i_combophy0_exit,
};

static int sun60i_combophy_resources_get(struct sun60i_combophy *cphy)
{
	int ret;

	ret = pm_runtime_resume_and_get(cphy->dev);
	if (ret)
		return ret;

	if (cphy->supply) {
		ret = regulator_enable(cphy->supply);
		if (ret)
			goto err_pm;
	}

	ret = reset_control_deassert(cphy->reset);
	if (ret)
		goto err_regulator;

	if (cphy->cfg->supported_type != PHY_TYPE_USB3) {
		ret = clk_set_rate(cphy->clks[SUN60I_COMBOPHY_CLK_SERDES].clk,
				   cphy->cfg->serdes_rate);
		if (ret)
			goto err_reset;
	}

	ret = clk_bulk_prepare_enable(cphy->num_clks, cphy->clks);
	if (ret)
		goto err_reset;

	return 0;

err_reset:
	reset_control_assert(cphy->reset);
err_regulator:
	if (cphy->supply)
		regulator_disable(cphy->supply);
err_pm:
	pm_runtime_put_sync(cphy->dev);
	return ret;
}

static void sun60i_combophy_resources_put(struct sun60i_combophy *cphy)
{
	clk_bulk_disable_unprepare(cphy->num_clks, cphy->clks);
	reset_control_assert(cphy->reset);
	if (cphy->supply)
		regulator_disable(cphy->supply);
	pm_runtime_put_sync(cphy->dev);
}

static int sun60i_combophy_init(struct phy *phy)
{
	struct sun60i_combophy *cphy = phy_get_drvdata(phy);
	int ret;

	guard(mutex)(&cphy->lock);
	ret = sun60i_combophy_resources_get(cphy);
	if (ret)
		return ret;

	if (!cphy->dp_lanes) {
		ret = cphy->cfg->init(cphy);
		if (ret) {
			sun60i_combophy_resources_put(cphy);
			return ret;
		}
	}
	cphy->initialized = true;
	return 0;
}

static int sun60i_combophy_exit(struct phy *phy)
{
	struct sun60i_combophy *cphy = phy_get_drvdata(phy);
	int ret = 0;

	guard(mutex)(&cphy->lock);
	cphy->initialized = false;
	if (!cphy->dp_lanes)
		ret = cphy->cfg->exit(cphy);
	sun60i_combophy_resources_put(cphy);

	return ret;
}

static void sun60i_combophy_dp_write_table(struct sun60i_combophy *cphy,
					  const struct sun60i_combophy_reg *regs,
					  unsigned int count)
{
	for (unsigned int i = 0; i < count; i++)
		sun60i_combophy0_usb3_write(cphy, regs[i].offset, regs[i].val);
}

#define DP_WRITE_TABLE(cphy, table) \
	sun60i_combophy_dp_write_table(cphy, table, ARRAY_SIZE(table))

static void sun60i_combophy_dp_program_usb(struct sun60i_combophy *cphy)
{
	bool reverse = cphy->orientation == TYPEC_ORIENTATION_REVERSE;

	DP_WRITE_TABLE(cphy, a733_dp_usb_common_0);
	if (reverse)
		DP_WRITE_TABLE(cphy, a733_dp_usb_reverse_0);
	else
		DP_WRITE_TABLE(cphy, a733_dp_usb_normal_0);
	DP_WRITE_TABLE(cphy, a733_dp_usb_common_1);
	if (reverse)
		DP_WRITE_TABLE(cphy, a733_dp_usb_reverse_1);
	else
		DP_WRITE_TABLE(cphy, a733_dp_usb_normal_1);
	DP_WRITE_TABLE(cphy, a733_dp_usb_common_2);
	if (reverse)
		DP_WRITE_TABLE(cphy, a733_dp_usb_reverse_2);
	else
		DP_WRITE_TABLE(cphy, a733_dp_usb_normal_2);
	DP_WRITE_TABLE(cphy, a733_dp_usb_common_3);
	if (reverse)
		DP_WRITE_TABLE(cphy, a733_dp_usb_reverse_3);
	else
		DP_WRITE_TABLE(cphy, a733_dp_usb_normal_3);
	DP_WRITE_TABLE(cphy, a733_dp_usb_common_4);
}

static unsigned int sun60i_combophy_dp_lane(struct sun60i_combophy *cphy,
					   unsigned int lane)
{
	if (cphy->dp_lanes == 2 && cphy->orientation == TYPEC_ORIENTATION_REVERSE)
		return 3 - lane;
	return lane;
}

static int sun60i_combophy_dp_program(struct sun60i_combophy *cphy,
				      unsigned int link_rate)
{
	struct regmap *syscon = cphy->syscon;
	u32 val, dir, reset_mask;
	int ret;

	dir = cphy->orientation == TYPEC_ORIENTATION_REVERSE ? PHY0_TYPEC_CONN_DIR : 0;
	/* The Pipe reset-select override is required by the Torrent PMA. */
	reset_mask = PHY0_RESET_N | PHY0_DP_LINK_RESET_N_SOFT |
		     PHY0_PIPE_LINK_RESET_N_SOFT | BIT(5);
	regmap_update_bits(syscon, SERDES_COMB0_LINK_CTRL0, reset_mask | PHY0_TYPEC_CONN_DIR, dir);
	regmap_clear_bits(syscon, SERDES_COMB0_LINK_CTRL2, PHY0_IDDQ_EN_SEL | PHY0_IDDQ_EN_SOFT);
	regmap_clear_bits(syscon, SERDES_COMB0_LINK_CTRL3,
			  PHY0_PMA_XCVR_PLLCLK_EN_LN | PHY0_PMA_XCVR_POWER_STATE_REQ_MASK);
	regmap_update_bits(syscon, SERDES_TOP_PIPE_MAP, SERDES_TOP_PIPE_MAP_MASK, 0x3210);
	regmap_set_bits(syscon, SERDES_COMB0_LINK_CTRL1,
			PHY0_PMA_CMN_PLL1_REFCLK_SEL | PHY0_PMA_CMN_PLL0_REFCLK_SEL |
			PHY0_PMA_CMN_REFCLK_DIG_SEL);

	if (cphy->dp_lanes == 2) {
		sun60i_combophy_dp_program_usb(cphy);
		for (unsigned int lane = 0; lane < 2; lane++) {
			unsigned int physical = sun60i_combophy_dp_lane(cphy, lane);

			sun60i_combophy0_usb3_write(cphy, TX_LANE(physical, 0xe7),
						    link_rate == 2700);
		}
		sun60i_combophy0_usb3_write(cphy, 0x01c1,
					    link_rate == 2700 ? 0x0701 : 0x0601);
	} else {
		DP_WRITE_TABLE(cphy, a733_dp_common_pre);
		switch (link_rate) {
		case 1620:
			DP_WRITE_TABLE(cphy, a733_dp_rbr);
			break;
		case 2700:
			DP_WRITE_TABLE(cphy, a733_dp_hbr);
			break;
		case 5400:
			DP_WRITE_TABLE(cphy, a733_dp_hbr2);
			break;
		default:
			return -EINVAL;
		}
		DP_WRITE_TABLE(cphy, a733_dp_common_post);
	}

	sun60i_combophy0_usb3_write(cphy, CMN_PLL1_SS_CTRL1_M0, cphy->dp_ssc ? 1 : 2);
	for (unsigned int lane = 0; lane < 4; lane++) {
		unsigned int reg = 0xf000 + lane * 0x100;
		u16 polarity = readw(cphy->base + 2 * reg);

		polarity &= ~BIT(8);
		if (cphy->dp_polarity & BIT(lane))
			polarity |= BIT(8);
		sun60i_combophy0_usb3_write(cphy, reg, polarity);
	}

	fsleep(1000);
	regmap_set_bits(syscon, SERDES_COMB0_LINK_CTRL0, PHY0_RESET_N);
	fsleep(1000);
	regmap_set_bits(syscon, SERDES_COMB0_LINK_CTRL0, PHY0_DP_LINK_RESET_N_SOFT);
	fsleep(1000);
	regmap_set_bits(syscon, SERDES_COMB0_LINK_CTRL0, reset_mask);
	regmap_set_bits(syscon, SERDES_TOP_ISOLATION_CTRL, 0xff1);
	ret = regmap_read_poll_timeout(syscon, SERDES_COMB0_LINK_STUS0, val,
				       val & PHY0_PMA_CMN_READY, 10, 20000);
	if (ret)
		return ret;

	regmap_set_bits(syscon, SERDES_COMB0_LINK_CTRL3, PHY0_PMA_XCVR_PLLCLK_EN_LN);
	ret = regmap_read_poll_timeout(syscon, SERDES_COMB0_LINK_STUS0, val,
				       val & PHY0_DP_PLL_READY, 10, 20000);
	if (ret)
		return ret;

	regmap_update_bits(syscon, SERDES_COMB0_LINK_CTRL3,
			   PHY0_PMA_XCVR_POWER_STATE_REQ_MASK,
			   PHY0_PMA_XCVR_POWER_STATE_REQ_LN(1));
	return regmap_read_poll_timeout(syscon, SERDES_COMB0_LINK_STUS0, val,
					val & PHY0_DP_POWER_STATE_ACK, 10, 20000);
}

static void sun60i_combophy_dp_aux_enable(struct sun60i_combophy *cphy)
{
	struct regmap *syscon = cphy->syscon;

	regmap_update_bits(syscon, SERDES_AUX_CTRL0, SERDES_AUX_BIAS_MASK |
			   SERDES_AUX_ENABLE | SERDES_AUX_TX,
			   SERDES_AUX_BIAS_VALUE | SERDES_AUX_ENABLE);
	/* Receiver termination calibration and offset. */
	regmap_update_bits(syscon, SERDES_AUX_CTRL1,
			   BIT(28) | BIT(24) | BIT(16) | GENMASK(12, 8) | GENMASK(4, 0),
			   BIT(16) | (0xe << 8) | 0xd);
	regmap_write(syscon, SERDES_AUX_CTRL2, 0);
	regmap_set_bits(syscon, SERDES_AUX_CTRL0, SERDES_AUX_BG_DECAP_ENABLE);
}

static int sun60i_combophy_dp_init(struct phy *phy)
{
	struct sun60i_combophy *cphy = phy_get_drvdata(phy);
	int ret;

	guard(mutex)(&cphy->lock);
	ret = sun60i_combophy_resources_get(cphy);
	if (ret)
		return ret;

	sun60i_combophy_dp_aux_enable(cphy);
	if (cphy->dp_lanes) {
		ret = sun60i_combophy_dp_program(cphy, cphy->dp_rate);
		if (ret) {
			sun60i_combophy_resources_put(cphy);
			return ret;
		}
	}

	cphy->dp_initialized = true;
	return 0;
}

static int sun60i_combophy_dp_exit(struct phy *phy)
{
	struct sun60i_combophy *cphy = phy_get_drvdata(phy);

	guard(mutex)(&cphy->lock);
	cphy->dp_initialized = false;
	regmap_clear_bits(cphy->syscon, SERDES_AUX_CTRL0,
			  SERDES_AUX_ENABLE | SERDES_AUX_BG_DECAP_ENABLE);
	sun60i_combophy_resources_put(cphy);
	return 0;
}

static int sun60i_combophy_dp_set_mode(struct phy *phy, enum phy_mode mode, int submode)
{
	struct sun60i_combophy *cphy = phy_get_drvdata(phy);
	unsigned int lanes = 0;
	int ret;

	guard(mutex)(&cphy->lock);
	if (mode == PHY_MODE_DP)
		lanes = submode == TYPEC_DP_STATE_D || submode == TYPEC_DP_STATE_F ? 2 : 4;

	if (lanes == cphy->dp_lanes)
		return 0;

	cphy->dp_lanes = lanes;
	if (lanes) {
		cphy->dp_rate = 2700;
		cphy->dp_ssc = false;
		if (!cphy->dp_initialized)
			return 0;

		ret = sun60i_combophy_dp_program(cphy, cphy->dp_rate);
		if (ret) {
			cphy->dp_lanes = 0;
			if (cphy->initialized)
				sun60i_combophy_restore_usb3(cphy);
		}
		return ret;
	}

	if (cphy->initialized)
		return sun60i_combophy_restore_usb3(cphy);

	return 0;
}

static int sun60i_combophy_dp_check(struct sun60i_combophy *cphy,
				    const struct phy_configure_opts_dp *dp)
{
	if ((dp->lanes != 1 && dp->lanes != 2 && dp->lanes != 4) ||
	    dp->lanes > cphy->dp_lanes)
		return -EINVAL;

	if (dp->set_rate && (dp->link_rate != 2700 && dp->link_rate != 5400 &&
			     (dp->link_rate != 1620 || cphy->dp_lanes == 2)))
		return -EINVAL;

	if (dp->set_voltages)
		for (unsigned int i = 0; i < dp->lanes; i++)
			if (dp->voltage[i] > 3 || dp->pre[i] > 3 - dp->voltage[i])
				return -EINVAL;

	return 0;
}

static int sun60i_combophy_dp_validate(struct phy *phy, enum phy_mode mode,
				       int submode, union phy_configure_opts *opts)
{
	struct sun60i_combophy *cphy = phy_get_drvdata(phy);

	if (mode != PHY_MODE_DP)
		return -EINVAL;

	guard(mutex)(&cphy->lock);
	return sun60i_combophy_dp_check(cphy, &opts->dp);
}

static void sun60i_combophy_dp_set_voltage(struct sun60i_combophy *cphy,
					   const struct phy_configure_opts_dp *dp)
{
	const struct sun60i_dp_signal (*table)[4];

	switch (cphy->dp_rate) {
	case 1620:
		table = a733_dp_signal_1g62;
		break;
	case 2700:
		table = a733_dp_signal_2g7;
		break;
	default:
		table = a733_dp_signal_5g4;
		break;
	}

	for (unsigned int i = 0; i < dp->lanes; i++) {
		unsigned int lane = sun60i_combophy_dp_lane(cphy, i);
		const struct sun60i_dp_signal *level = &table[dp->voltage[i]][dp->pre[i]];

		sun60i_combophy0_usb3_write(cphy, TX_LANE(lane, 0x1e7), 1);
		udelay(10);
		sun60i_combophy0_usb3_write(cphy, TX_LANE(lane, 0x40), 0x08a4);
		sun60i_combophy0_usb3_write(cphy, TX_LANE(lane, 0xc6), level->txdrv[i]);
		sun60i_combophy0_usb3_write(cphy, TX_LANE(lane, 0x50), level->magnitude[i]);
		sun60i_combophy0_usb3_write(cphy, TX_LANE(lane, 0x4c), level->postcursor[i]);
		udelay(10);
		sun60i_combophy0_usb3_write(cphy, TX_LANE(lane, 0x1e7), 0);
	}
}

static int sun60i_combophy_dp_configure(struct phy *phy, union phy_configure_opts *opts)
{
	struct sun60i_combophy *cphy = phy_get_drvdata(phy);
	const struct phy_configure_opts_dp *dp = &opts->dp;
	int ret;

	guard(mutex)(&cphy->lock);
	ret = sun60i_combophy_dp_check(cphy, dp);
	if (ret)
		return ret;

	if (dp->set_rate && (dp->link_rate != cphy->dp_rate || dp->ssc != cphy->dp_ssc)) {
		cphy->dp_ssc = dp->ssc;
		ret = sun60i_combophy_dp_program(cphy, dp->link_rate);
		if (ret) {
			cphy->dp_rate = 0;
			return ret;
		}
		cphy->dp_rate = dp->link_rate;
	}

	if (dp->set_lanes) {
		u16 inactive = cphy->dp_lanes == 2 ? 0 : (0xf & ~GENMASK(dp->lanes - 1, 0));

		sun60i_combophy0_usb3_write(cphy, 0x4011, BIT(8) | inactive);
	}
	if (dp->set_voltages)
		sun60i_combophy_dp_set_voltage(cphy, dp);

	return 0;
}

static const struct phy_ops sun60i_combophy_dp_ops = {
	.init = sun60i_combophy_dp_init,
	.exit = sun60i_combophy_dp_exit,
	.set_mode = sun60i_combophy_dp_set_mode,
	.validate = sun60i_combophy_dp_validate,
	.configure = sun60i_combophy_dp_configure,
	.owner = THIS_MODULE,
};

static int sun60i_combophy_calibrate(struct phy *phy)
{
	struct sun60i_combophy *cphy = phy_get_drvdata(phy);

	if (cphy->cfg->supported_type == PHY_TYPE_USB3) {
		/* Hand over PIPE and UTMI clocks to SerDes after reset. */
		regmap_update_bits(cphy->syscon, SERDES_USB3P1_BGR,
				   USB3P1_ONLY_UTMI_CLK_SEL |
				   USB3P1_ONLY_PIPE_CLK_SEL |
				   USB3P1_BGR_RST_MASK, 0);
	}

	return 0;
}

static const struct phy_ops sun60i_combophy_ops = {
	.init = sun60i_combophy_init,
	.calibrate = sun60i_combophy_calibrate,
	.exit = sun60i_combophy_exit,
	.owner = THIS_MODULE,
};

static struct phy *sun60i_combophy_xlate(struct device *dev,
					const struct of_phandle_args *args)
{
	struct sun60i_combophy *cphy = dev_get_drvdata(dev);

	if (args->args_count != 1)
		return ERR_PTR(-EINVAL);

	if (args->args[0] == PHY_TYPE_DP && cphy->dp_phy)
		return cphy->dp_phy;

	if (args->args[0] != cphy->cfg->supported_type)
		return ERR_PTR(-EINVAL);

	return cphy->phy;
}

static void sun60i_combophy_usb3_bgr_disable(void *data)
{
	struct sun60i_combophy *cphy = data;

	regmap_clear_bits(cphy->syscon, SERDES_USB3P1_BGR,
			  USB3P1_ACLK_EN | USB3P1_HCLK_EN |
			  USB3P1_USB2P0_PHY_RSTN | USB3P1_BGR_RST_MASK);
	clk_bulk_disable_unprepare(cphy->num_clks, cphy->clks);
	reset_control_assert(cphy->reset);
	pm_runtime_put_sync(cphy->dev);
}

static int sun60i_combophy_usb3_bgr_enable(struct sun60i_combophy *cphy)
{
	int ret;

	ret = pm_runtime_resume_and_get(cphy->dev);
	if (ret)
		return ret;

	ret = reset_control_deassert(cphy->reset);
	if (ret)
		goto err_pm;

	ret = clk_set_rate(cphy->clks[SUN60I_COMBOPHY_CLK_SERDES].clk,
			   cphy->cfg->serdes_rate);
	if (ret)
		goto err_reset;

	ret = clk_bulk_prepare_enable(cphy->num_clks, cphy->clks);
	if (ret)
		goto err_reset;

	/* Un-gate USB3P1 BGR before DWC3 reads GSNPSID during probe. */
	/* Keep CCU PIPE and UTMI clocks selected until controller resets finish. */
	regmap_set_bits(cphy->syscon, SERDES_USB3P1_BGR,
			USB3P1_ACLK_EN | USB3P1_HCLK_EN |
			USB3P1_USB2P0_PHY_RSTN | USB3P1_BGR_RST_MASK);

	return devm_add_action_or_reset(cphy->dev,
					sun60i_combophy_usb3_bgr_disable, cphy);

err_reset:
	reset_control_assert(cphy->reset);
err_pm:
	pm_runtime_put_sync(cphy->dev);
	return ret;
}

#if IS_ENABLED(CONFIG_TYPEC)
static int sun60i_combophy_typec_mux_set(struct typec_mux_dev *mux,
					struct typec_mux_state *state)
{
	struct sun60i_combophy *cphy = typec_mux_get_drvdata(mux);

	if (state->mode == TYPEC_STATE_USB || state->mode == TYPEC_STATE_SAFE)
		return phy_set_mode(cphy->dp_phy, PHY_MODE_INVALID);

	if (!state->alt || state->alt->svid != USB_TYPEC_DP_SID)
		return -EOPNOTSUPP;

	switch (state->mode) {
	case TYPEC_DP_STATE_C:
	case TYPEC_DP_STATE_D:
	case TYPEC_DP_STATE_E:
	case TYPEC_DP_STATE_F:
		return phy_set_mode_ext(cphy->dp_phy, PHY_MODE_DP, state->mode);
	default:
		return -EOPNOTSUPP;
	}
}

static void sun60i_combophy_typec_mux_unregister(void *data)
{
	typec_mux_unregister(data);
}

static int sun60i_combophy_typec_mux_register(struct sun60i_combophy *cphy)
{
	struct typec_mux_desc desc = {
		.drvdata = cphy,
		.fwnode = dev_fwnode(cphy->dev),
		.set = sun60i_combophy_typec_mux_set,
	};

	if (!device_property_read_bool(cphy->dev, "mode-switch"))
		return 0;

	cphy->mux = typec_mux_register(cphy->dev, &desc);
	if (IS_ERR(cphy->mux))
		return dev_err_probe(cphy->dev, PTR_ERR(cphy->mux),
				     "failed to register Type-C mux\n");

	return devm_add_action_or_reset(cphy->dev,
					sun60i_combophy_typec_mux_unregister,
					cphy->mux);
}

static int sun60i_combophy_typec_switch_set(struct typec_switch_dev *sw,
					    enum typec_orientation orientation)
{
	struct sun60i_combophy *cphy = typec_switch_get_drvdata(sw);

	guard(mutex)(&cphy->lock);

	if (orientation == TYPEC_ORIENTATION_NONE ||
	    orientation == cphy->orientation)
		return 0;

	cphy->orientation = orientation;
	if (cphy->sbu1_bias)
		gpiod_set_value_cansleep(cphy->sbu1_bias,
					 orientation == TYPEC_ORIENTATION_REVERSE);
	if (cphy->sbu2_bias)
		gpiod_set_value_cansleep(cphy->sbu2_bias,
					 orientation == TYPEC_ORIENTATION_NORMAL);

	if (cphy->dp_lanes)
		return cphy->dp_initialized ?
			sun60i_combophy_dp_program(cphy, cphy->dp_rate) : 0;
	if (cphy->initialized)
		return sun60i_combophy0_usb3_apply_orientation(cphy);

	return 0;
}

static void sun60i_combophy_typec_switch_unregister(void *data)
{
	typec_switch_unregister(data);
}

static int sun60i_combophy_typec_switch_register(struct sun60i_combophy *cphy)
{
	struct typec_switch_desc sw_desc = {
		.drvdata = cphy,
		.fwnode = dev_fwnode(cphy->dev),
		.set = sun60i_combophy_typec_switch_set,
	};

	if (!device_property_read_bool(cphy->dev, "orientation-switch"))
		return 0;

	cphy->sw = typec_switch_register(cphy->dev, &sw_desc);
	if (IS_ERR(cphy->sw))
		return dev_err_probe(cphy->dev, PTR_ERR(cphy->sw),
				     "failed to register typec switch\n");

	return devm_add_action_or_reset(cphy->dev,
					sun60i_combophy_typec_switch_unregister,
					cphy->sw);
}
#else
static int sun60i_combophy_typec_mux_register(struct sun60i_combophy *cphy)
{
	return device_property_read_bool(cphy->dev, "mode-switch") ? -ENODEV : 0;
}

static int sun60i_combophy_typec_switch_register(struct sun60i_combophy *cphy)
{
	return 0;
}
#endif

static int sun60i_combophy_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct sun60i_combophy *cphy;
	struct phy_provider *provider;
	u32 polarity;
	int ret;

	cphy = devm_kzalloc(dev, sizeof(*cphy), GFP_KERNEL);
	if (!cphy)
		return -ENOMEM;

	ret = devm_mutex_init(dev, &cphy->lock);
	if (ret)
		return ret;

	cphy->dev = dev;
	cphy->orientation = TYPEC_ORIENTATION_NORMAL;
	cphy->cfg = device_get_match_data(dev);
	if (!cphy->cfg)
		return -EINVAL;

	cphy->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(cphy->base))
		return PTR_ERR(cphy->base);

	cphy->syscon = syscon_regmap_lookup_by_phandle(dev->of_node,
						      "allwinner,serdes-syscon");
	if (IS_ERR(cphy->syscon))
		return dev_err_probe(dev, PTR_ERR(cphy->syscon), "missing SerDes syscon\n");

	cphy->num_clks = ARRAY_SIZE(sun60i_combophy_clks);
	for (int i = 0; i < cphy->num_clks; i++)
		cphy->clks[i].id = sun60i_combophy_clks[i];

	ret = devm_clk_bulk_get(dev, cphy->num_clks, cphy->clks);
	if (ret)
		return dev_err_probe(dev, ret, "missing clocks\n");

	cphy->reset = devm_reset_control_get_shared(dev, NULL);
	if (IS_ERR(cphy->reset))
		return dev_err_probe(dev, PTR_ERR(cphy->reset), "missing reset\n");

	cphy->supply = devm_regulator_get_optional(dev, "phy");
	if (IS_ERR(cphy->supply)) {
		if (PTR_ERR(cphy->supply) != -ENODEV)
			return dev_err_probe(dev, PTR_ERR(cphy->supply), "no PHY supply\n");
		cphy->supply = NULL;
	}

	platform_set_drvdata(pdev, cphy);
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;

	if (cphy->cfg->supported_type == PHY_TYPE_USB3) {
		ret = sun60i_combophy_usb3_bgr_enable(cphy);
		if (ret)
			return ret;

		cphy->sbu1_bias = devm_gpiod_get_optional(dev, "sbu1-bias", GPIOD_OUT_LOW);
		if (IS_ERR(cphy->sbu1_bias))
			return dev_err_probe(dev, PTR_ERR(cphy->sbu1_bias),
					     "failed to get SBU1 bias GPIO\n");

		cphy->sbu2_bias = devm_gpiod_get_optional(dev, "sbu2-bias", GPIOD_OUT_HIGH);
		if (IS_ERR(cphy->sbu2_bias))
			return dev_err_probe(dev, PTR_ERR(cphy->sbu2_bias),
					     "failed to get SBU2 bias GPIO\n");

		if (!device_property_read_u32(dev, "allwinner,dp-lane-polarities", &polarity))
			cphy->dp_polarity = polarity;

		cphy->dp_phy = devm_phy_create(dev, NULL, &sun60i_combophy_dp_ops);
		if (IS_ERR(cphy->dp_phy))
			return PTR_ERR(cphy->dp_phy);
		phy_set_drvdata(cphy->dp_phy, cphy);

		ret = sun60i_combophy_typec_switch_register(cphy);
		if (ret)
			return ret;

		ret = sun60i_combophy_typec_mux_register(cphy);
		if (ret)
			return ret;
	}

	cphy->phy = devm_phy_create(dev, NULL, &sun60i_combophy_ops);
	if (IS_ERR(cphy->phy))
		return dev_err_probe(dev, PTR_ERR(cphy->phy),
				     "cannot create PHY\n");

	phy_set_drvdata(cphy->phy, cphy);
	provider = devm_of_phy_provider_register(dev, sun60i_combophy_xlate);
	return PTR_ERR_OR_ZERO(provider);
}

static const struct of_device_id sun60i_combophy_of_match[] = {
	{
		.compatible = "allwinner,sun60i-a733-combophy0",
		.data = &sun60i_combophy0_cfg,
	},
	{ }
};
MODULE_DEVICE_TABLE(of, sun60i_combophy_of_match);

static struct platform_driver sun60i_combophy0_driver = {
	.probe = sun60i_combophy_probe,
	.driver = {
		.name = "sun60i-combophy0",
		.of_match_table = sun60i_combophy_of_match,
	},
};
module_platform_driver(sun60i_combophy0_driver);

MODULE_AUTHOR("Alastair D'Silva <alastair@d-silva.org>");
MODULE_DESCRIPTION("Allwinner A733 Combo PHY 0 for USB3 and DisplayPort");
MODULE_LICENSE("GPL");
