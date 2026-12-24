/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * DisplayPort transmitter driver
 *
 * Copyright (C) 2026 Trilinear Technologies
 * Copyright 2026 Cix Technology Group Co., Ltd.
 */

#ifndef DPTX_H
#define DPTX_H

#include <linux/bits.h>
#include <linux/mutex.h>

#include <drm/bridge/trilinear_dp.h>
#include <drm/display/drm_dp_helper.h>
#include <drm/drm_bridge.h>
#include <drm/drm_connector.h>

#include "dptx_hw.h"

#define DPTX_MAX_RATE(rate, lanes, bpp) ((rate) * (lanes) * 8 / (bpp))

#define bridge_to_dp(_bridge) \
	container_of(_bridge, struct dptx_dev, bridge)

#define DPTX_MAX_FREQ 600000
#define DP_MAX_TRAINING_LOOP 3

enum dptx_state {
	DPTX_STATE_DISCONNECTED = 0,
	DPTX_STATE_CONFIGURED = BIT(0),
	DPTX_STATE_INITIALIZED = BIT(1),
	DPTX_STATE_READY = BIT(2),
	DPTX_STATE_CONNECTED = BIT(3),
	DPTX_STATE_ENABLED = BIT(6),
	DPTX_STATE_SUSPENDED = BIT(7),
	DPTX_STATE_SHUTDOWN = BIT(9),
};

struct dptx_mode {
	u8 bw_code;
	u8 lane_cnt;
	int pclock;
	int link_rate;
};

struct dptx_config {
	int bpp;
	int bpc;
	enum dp_pixelformat format;
	u32 colorspace;
	u8 content_type;
};

struct dptx_dev;
struct dp_hw;
struct phy;
struct task_struct;

struct dptx_ops {
	int (*detect)(struct dptx_dev *dp);
	enum drm_connector_status (*detect_status)(struct dptx_dev *dp);
	int (*prepare)(struct dptx_dev *dp);
	int (*unprepare)(struct dptx_dev *dp);
	int (*encoder_enable)(struct dptx_dev *dp, unsigned int stream_id,
			      int enable);
	int (*mode_configure)(struct dptx_dev *dp, int pclk, u8 bw, u8 bpp,
			      bool downshift);
	void (*replay_deferred_hotplug)(struct dptx_dev *dp);
	void (*quiesce_hpd)(struct dptx_dev *dp);
};

struct dptx_dev {
	struct drm_bridge bridge;
	struct drm_bridge *next_bridge;
	struct device *dev;
	struct phy *phy;
	int irq;
	bool irq_suspended;
	bool hpd_stopped;
	bool attached;
	struct device *link_consumer;
	/* Set when the platform device is gone; the bridge may still be in use. */
	bool released;
	/* Link limits of the current sink, clamped to the controller ones. */
	int link_max_rate;
	int link_max_lanes;

	struct delayed_work hpd_event_work;
	struct delayed_work hpd_irq_work;
	u32 phy_dp_tries;
	enum drm_connector_status force_hpd;
	/* Tasks whose detect or hpd_notify result is currently echoing back. */
	struct task_struct *detect_task;
	struct task_struct *notify_task;
	struct dptx_mode mode;
	/* Adjusted mode of the enabled stream, cached for the hotplug workers. */
	struct drm_display_mode adjusted_mode;
	enum dptx_state state;
	u32 pixel_per_cycle;
	u32 active_stream_cnt;
	/* Serializes the DP state against the hotplug workers. */
	struct mutex lock;
	u32 active_streams;
	struct dptx_config config;
	const struct dptx_ops *ops;
	struct dp_hw *hw;
	const struct dptx_plat_data *soc_data;
	bool oob_hpd;
	void *soc_priv;
};

int dptx_get_lanes(struct dptx_dev *dp, int link_rate, int pclk, u8 bpp);

#endif /* DPTX_H */
