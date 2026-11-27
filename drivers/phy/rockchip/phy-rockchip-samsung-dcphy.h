/* SPDX-License-Identifier: GPL-2.0+ */
/* Copyright (C) 2025 Rockchip Electronics Co.Ltd */
#ifndef _PHY_ROCKCHIP_SAMSUNG_DCPHY_H_
#define _PHY_ROCKCHIP_SAMSUNG_DCPHY_H_

#include <linux/atomic.h>
#include <linux/mutex.h>

struct csi2_dphy;
struct v4l2_subdev;

enum hs_drv_res_ohm {
	STRENGTH_30_OHM = 0x8,
	STRENGTH_31_2_OHM,
	STRENGTH_32_5_OHM,
	STRENGTH_34_OHM,
	STRENGTH_35_5_OHM,
	STRENGTH_37_OHM,
	STRENGTH_39_OHM,
	STRENGTH_41_OHM,
	STRENGTH_43_OHM = 0x0,
	STRENGTH_46_OHM,
	STRENGTH_49_OHM,
	STRENGTH_52_OHM,
	STRENGTH_56_OHM,
	STRENGTH_60_OHM,
	STRENGTH_66_OHM,
	STRENGTH_73_OHM,
};

struct hs_drv_res_cfg {
	enum hs_drv_res_ohm clk_hs_drv_up_ohm;
	enum hs_drv_res_ohm clk_hs_drv_down_ohm;
	enum hs_drv_res_ohm data_hs_drv_up_ohm;
	enum hs_drv_res_ohm data_hs_drv_down_ohm;
};

struct samsung_mipi_dcphy_plat_data {
	const struct hs_drv_res_cfg *dphy_hs_drv_res_cfg;
	u32 dphy_tx_max_lane_kbps;
};

struct samsung_mipi_phy {
	struct phy *phy;
	unsigned int lanes;
	struct reset_control *phy_rst;
	union {
		/* RX only */
		struct {
			unsigned long long hs_clk_rate;
			u16 hsfreq_cfg;
		};
		/* TX only */
		struct {
			struct {
				unsigned long long rate;
				u8 prediv;
				u16 fbdiv;
				long dsm;
				u8 scaler;

				bool ssc_en;
				u8 mfr;
				u8 mrr;
			} pll;
		};
	};
};

struct samsung_mipi_dcphy {
	struct device *dev;
	struct clk *ref_clk;
	struct clk *pclk;
	struct regmap *regmap;
	struct regmap *grf_regmap;
	struct reset_control *apb_rst;
	struct reset_control *grf_apb_rst;
	struct samsung_mipi_phy tx;
	struct samsung_mipi_phy rx;
	u8 type;
	bool legacy_mismatch;

	/* State used by the Rockchip ISP39 subdevice receiver. */
	struct mutex mutex;
	struct csi2_dphy *dphy_dev[2];
	atomic_t stream_cnt;
	int dphy_dev_num;
	bool c_option;
	int (*stream_on)(struct csi2_dphy *dphy, struct v4l2_subdev *sd);
	int (*stream_off)(struct csi2_dphy *dphy, struct v4l2_subdev *sd);

	const struct samsung_mipi_dcphy_plat_data *pdata;
};

#endif
