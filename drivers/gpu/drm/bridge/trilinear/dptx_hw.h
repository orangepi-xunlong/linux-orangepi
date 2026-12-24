/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * DisplayPort transmitter hardware interface
 *
 * Copyright (C) 2026 Trilinear Technologies
 * Copyright 2026 Cix Technology Group Co., Ltd.
 */

#ifndef DPTX_HW_H
#define DPTX_HW_H

#include <linux/clk.h>
#include <linux/io.h>
#include <linux/interrupt.h>

#include <drm/display/drm_dp_helper.h>
#include <drm/drm_modes.h>

#define DPTX_MST_SOURCE_NUMBER 2
#define DP_STREAM_MAX 4
#define DPTX_MAX_LANES 4

#define DPTX_MAX_SDP 7
#define DPTX_VSC_SDP 1

struct dptx_hw_ops;
struct phy;
struct reset_control;
struct drm_device;

struct dp_sink_caps {
	bool enhanced_framing;
	bool tps3_supported;
	bool tps4_supported;
	bool vsc_supported;
	u8 max_lanes;
	int max_rate;
};

struct dp_hw {
	struct device *dev;
	void __iomem *base;
	struct clk *apb_clk;
	struct clk *stream_clk[DP_STREAM_MAX];
	struct reset_control *reset;
	int (*aux_set_tx)(void *priv, bool tx);
	void *aux_priv;
	u16 aux_clock_mhz;
	struct drm_dp_aux aux;
	bool aux_registered;
	bool phy_ready_in_configure;
	u8 dpcd[DP_RECEIVER_CAP_SIZE];
	u8 downstream_ports[DP_MAX_DOWNSTREAM_PORTS];
	u8 train_setting[DPTX_MAX_LANES];
	struct dp_sink_caps caps;
	void (*hpd_event_callback)(void *data);
	void (*hpd_irq_callback)(void *data);
	const struct dptx_hw_ops *ops;
	void *data;
};

struct dptx_hw_ops {
	bool (*hpd_state)(struct dp_hw *hw);
	bool (*sink_present)(struct dp_hw *hw);

	void (*host_enable)(struct dp_hw *hw, bool enable);
	void (*reset)(struct dp_hw *hw, bool assert);
	void (*core_enable)(struct dp_hw *hw, int source_id, bool enable);

	int (*apb_clock)(struct dp_hw *hw, bool enable);

	int (*link_train)(struct dp_hw *hw, struct phy *phy, u8 bw_code,
			  u8 lane_cnt);

	int (*link_status)(struct dp_hw *hw, u8 lane_cnt);

	int (*aux_register)(struct dp_hw *hw, struct drm_device *drm);
	void (*aux_unregister)(struct dp_hw *hw);

	int (*dpcd_power_up)(struct dp_hw *hw, unsigned int delay_ms);
	int (*dpcd_power_down)(struct dp_hw *hw, bool hpd);
	int (*dpcd_sink_caps)(struct dp_hw *hw);
	bool (*vsc_supported)(struct dp_hw *hw);

	int (*stream_clock_enable)(struct dp_hw *hw, unsigned int stream_id,
				   bool enable);
	int (*stream_clock_rate_set)(struct dp_hw *hw, unsigned int stream_id,
				     unsigned long rate);
	void (*stream_timing)(struct dp_hw *hw, unsigned int stream_id,
			      const struct drm_display_mode *mode, u8 bpp,
			      u8 lane_cnt, u32 link_rate,
			      u32 pixel_per_cycle);
	void (*stream_enable)(struct dp_hw *hw, unsigned int stream_id,
			      bool enable);

	int (*stream_format_set)(struct dp_hw *hw, unsigned int stream_id,
				 enum dp_pixelformat format, u32 colorspace,
				 u8 bpc, u8 content_type);

	irqreturn_t (*irq)(struct dp_hw *hw);
};

struct hdmi_codec_params;
int dptx_hw_audio_prepare(struct dp_hw *hw, struct hdmi_codec_params *params);
void dptx_hw_audio_shutdown(struct dp_hw *hw);
void dptx_hw_audio_mute(struct dp_hw *hw, bool mute);

struct dp_hw *dptx_hw_init(struct device *dev, void *data, unsigned int num_stream_clks,
			   void (*hpd_event_callback)(void *data),
			   void (*hpd_irq_callback)(void *data));

#endif /* DPTX_HW_H */
