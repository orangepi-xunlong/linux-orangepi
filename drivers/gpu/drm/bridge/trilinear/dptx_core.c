// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 Trilinear Technologies
 * Copyright 2026 Cix Technology Group Co., Ltd.
 */

#include <linux/delay.h>
#include <linux/device.h>
#include <linux/irq.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_graph.h>
#include <linux/of_irq.h>
#include <linux/phy/phy.h>
#include <linux/sched.h>
#include <linux/usb/typec_dp.h>
#include <linux/workqueue.h>

#include <drm/drm_bridge.h>

#include "dptx.h"
#include "dptx_drm.h"
#include "dptx_hw.h"

#define DEFAULT_DP_POWER_ON_DELAY_MS 4
#define DP_HPD_MAX_TRIES 100

static unsigned int dptx_power_on_delay_ms = DEFAULT_DP_POWER_ON_DELAY_MS;
module_param_named(power_on_delay_ms, dptx_power_on_delay_ms, uint, 0444);
MODULE_PARM_DESC(power_on_delay_ms,
		 "Delay after powering the sink up, in msec (default: 4)");

static bool dptx_regs_accessible(struct dptx_dev *dp)
{
	return !(dp->state & DPTX_STATE_SUSPENDED) &&
	       (dp->state & DPTX_STATE_INITIALIZED);
}

static bool dptx_get_hpd_state(struct dptx_dev *dp)
{
	if (dp->oob_hpd && dp->force_hpd != connector_status_unknown)
		return dp->force_hpd == connector_status_connected;

	return dp->hw->ops->hpd_state(dp->hw);
}

static bool dptx_phy_supports_link(struct dptx_dev *dp, int link_rate, int lanes)
{
	union phy_configure_opts opts = {
		.dp = {
			.link_rate = link_rate / 100,
			.lanes = lanes,
			.set_rate = true,
			.set_lanes = true,
		},
	};
	int ret;

	ret = phy_validate(dp->phy, PHY_MODE_DP, 0, &opts);
	return !ret || ret == -EOPNOTSUPP;
}

int dptx_get_lanes(struct dptx_dev *dp, int link_rate, int pclk, u8 bpp)
{
	int max_lanes = dp->link_max_lanes;
	int i;

	for (i = 1; i <= max_lanes; i <<= 1) {
		if (pclk <= DPTX_MAX_RATE(link_rate, i, bpp ? bpp : 24) &&
		    dptx_phy_supports_link(dp, link_rate, i))
			return i;
	}

	return 0;
}

static int dptx_mode_configure(struct dptx_dev *dp, int pclk, u8 bw, u8 bpp,
			       bool downshift)
{
	int lane_cnt;
	int bw_code;
	int link_rate;

	if (!downshift) {
		bw_code = bw;
	} else {
		link_rate = drm_dp_bw_code_to_link_rate(bw);
		if (link_rate > 540000)
			bw_code = DP_LINK_BW_5_4;
		else if (link_rate > 270000)
			bw_code = DP_LINK_BW_2_7;
		else if (link_rate > 162000)
			bw_code = DP_LINK_BW_1_62;
		else
			return -EINVAL;
	}

	link_rate = drm_dp_bw_code_to_link_rate(bw_code);
	lane_cnt = dptx_get_lanes(dp, link_rate, pclk, bpp);
	if (!lane_cnt)
		return -EINVAL;

	dp->mode.bw_code = bw_code;
	dp->mode.link_rate = link_rate;
	dp->mode.lane_cnt = lane_cnt;
	dp->mode.pclock = pclk;

	return 0;
}

static struct drm_display_mode *dptx_get_mode(struct dptx_dev *dp,
					      unsigned int stream_id)
{
	if (stream_id >= DPTX_MST_SOURCE_NUMBER)
		return NULL;

	if (!(dp->active_streams & BIT(stream_id)))
		return NULL;

	return &dp->adjusted_mode;
}

static void dptx_active_streams(struct dptx_dev *dp)
{
	struct drm_display_mode *mode;
	int i;

	if (!dp->attached)
		return;

	for (i = 0; i < DPTX_MST_SOURCE_NUMBER; i++) {
		if (!(dp->active_streams & BIT(i)))
			continue;

		mode = dptx_get_mode(dp, i);
		if (!mode)
			continue;

		dp->hw->ops->stream_timing(dp->hw, i, mode,
					   dp->config.bpp,
					   dp->mode.lane_cnt, dp->mode.link_rate,
					   dp->pixel_per_cycle);
	}
}

static int dptx_stream_hw_cfg(struct dptx_dev *dp, unsigned int stream_id)
{
	const struct dptx_config *config = &dp->config;
	struct drm_display_mode *mode = dptx_get_mode(dp, stream_id);
	int ret;

	if (!mode)
		return -EINVAL;

	ret = dp->hw->ops->stream_format_set(dp->hw, stream_id, config->format,
					     config->colorspace, config->bpc,
					     config->content_type);
	if (ret)
		return ret;

	dp->hw->ops->stream_timing(dp->hw, stream_id, mode,
				   dp->config.bpp, dp->mode.lane_cnt,
				   dp->mode.link_rate, dp->pixel_per_cycle);

	if (dp->soc_data->adapter_config)
		dp->soc_data->adapter_config(dp->soc_priv, stream_id,
				     config->format, dp->pixel_per_cycle == 2);

	return 0;
}

static int dptx_ctrl_stream_on(struct dptx_dev *dp, unsigned int stream_id)
{
	struct drm_display_mode *mode;
	unsigned long pixel_clock;
	int ret;

	if (stream_id >= DPTX_MST_SOURCE_NUMBER)
		return -EINVAL;

	mode = dptx_get_mode(dp, stream_id);
	if (!mode)
		return -EINVAL;

	pixel_clock = (unsigned long)mode->clock * 1000 / dp->pixel_per_cycle;
	ret = dp->hw->ops->stream_clock_rate_set(dp->hw, stream_id, pixel_clock);
	if (ret)
		return ret;

	ret = dp->hw->ops->stream_clock_enable(dp->hw, stream_id, true);
	if (ret)
		return ret;

	ret = dptx_stream_hw_cfg(dp, stream_id);
	if (ret) {
		dp->hw->ops->stream_clock_enable(dp->hw, stream_id, false);
		return ret;
	}

	dp->hw->ops->stream_enable(dp->hw, stream_id, true);

	dp->active_stream_cnt++;
	return 0;
}

static void dptx_ctrl_stream_off(struct dptx_dev *dp, unsigned int stream_id)
{
	dp->hw->ops->stream_enable(dp->hw, stream_id, false);
	dp->hw->ops->stream_clock_enable(dp->hw, stream_id, false);

	dp->active_stream_cnt--;
}

static void dptx_stop_streams(struct dptx_dev *dp)
{
	int i;

	if (!(dp->state & DPTX_STATE_INITIALIZED))
		return;

	for (i = 0; i < DPTX_MST_SOURCE_NUMBER; i++) {
		if (!(dp->active_streams & BIT(i)))
			continue;

		dptx_ctrl_stream_off(dp, i);
		dp->active_streams &= ~BIT(i);
	}

	if (!dp->active_stream_cnt)
		dp->state &= ~DPTX_STATE_ENABLED;
}

static int dptx_enable(struct dptx_dev *dp, unsigned int stream_id)
{
	int ret;

	if (stream_id >= DPTX_MST_SOURCE_NUMBER)
		return -EINVAL;

	if (dp->active_streams & BIT(stream_id))
		return 0;

	if (!(dp->state & DPTX_STATE_INITIALIZED) ||
	    !(dp->state & DPTX_STATE_READY)) {
		dev_dbg(dp->dev, "enable skipped, state=0x%x\n", dp->state);
		return 0;
	}

	dp->active_streams |= BIT(stream_id);
	ret = dptx_ctrl_stream_on(dp, stream_id);
	if (ret) {
		dp->active_streams &= ~BIT(stream_id);
		return ret;
	}

	dp->state |= DPTX_STATE_ENABLED;

	return 0;
}

static int dptx_disable(struct dptx_dev *dp, unsigned int stream_id)
{
	if (stream_id >= DPTX_MST_SOURCE_NUMBER)
		return -EINVAL;

	if (!(dp->state & DPTX_STATE_ENABLED) ||
	    !(dp->state & DPTX_STATE_INITIALIZED))
		return 0;

	if (dp->active_stream_cnt && (dp->active_streams & BIT(stream_id))) {
		dptx_ctrl_stream_off(dp, stream_id);
		dp->active_streams &= ~BIT(stream_id);
	}

	return 0;
}

static int dptx_train_loop(struct dptx_dev *dp)
{
	struct dptx_mode *mode = &dp->mode;
	struct dptx_mode orig = dp->mode;
	u8 bpp = dp->config.bpp;
	u8 prev_bw = mode->bw_code;
	u8 prev_lanes = mode->lane_cnt;
	u8 bw_code = mode->bw_code;
	int i;
	int j;
	int ret;

	for (i = 0; i < DP_MAX_TRAINING_LOOP; i++) {
		for (j = 0; j <= 3; j++) {
			if (!(dp->state & DPTX_STATE_READY) ||
			    !dptx_get_hpd_state(dp)) {
				ret = -ENODEV;
				goto err_restore;
			}

			ret = dp->hw->ops->link_train(dp->hw, dp->phy,
						      mode->bw_code,
						      mode->lane_cnt);
			if (!ret) {
				if (dp->active_stream_cnt &&
				    (mode->bw_code != prev_bw ||
				     mode->lane_cnt != prev_lanes))
					dptx_active_streams(dp);
				return 0;
			}

			if (ret != -EIO)
				goto err_restore;

			ret = dptx_mode_configure(dp, mode->pclock, bw_code,
						  bpp, true);
			if (ret < 0)
				break;

			bw_code = dp->mode.bw_code;
		}

		ret = dptx_mode_configure(dp, mode->pclock,
					  drm_dp_link_rate_to_bw_code(dp->link_max_rate),
					  bpp, false);
		if (ret < 0)
			goto err_restore;

		bw_code = dp->mode.bw_code;
	}

	ret = -EIO;
err_restore:
	dp->mode = orig;

	return ret;
}

static int dptx_read_sink_caps(struct dptx_dev *dp)
{
	int max_rate;
	int ret;

	ret = dp->hw->ops->dpcd_sink_caps(dp->hw);
	if (ret)
		return ret;

	if (!dp->hw->caps.max_lanes || !dp->hw->caps.max_rate)
		return -EINVAL;

	max_rate = drm_dp_bw_code_to_link_rate(dp->soc_data->max_bw_code);

	dp->link_max_lanes = min_t(u8, dp->hw->caps.max_lanes, DPTX_MAX_LANES);
	dp->link_max_rate = min_t(int, dp->hw->caps.max_rate, max_rate);

	while (dp->link_max_lanes &&
	       !dptx_phy_supports_link(dp, dp->link_max_rate, dp->link_max_lanes))
		dp->link_max_lanes >>= 1;
	if (!dp->link_max_lanes)
		return -EINVAL;

	return 0;
}

static int dptx_core_on(struct dptx_dev *dp)
{
	int i, ret;

	if (dp->state & DPTX_STATE_READY)
		return 0;

	dp->state |= DPTX_STATE_READY;

	for (i = 0; i < DPTX_MST_SOURCE_NUMBER; i++)
		dp->hw->ops->stream_enable(dp->hw, i, false);

	ret = phy_power_on(dp->phy);
	if (ret)
		goto err;

	ret = dp->hw->ops->dpcd_power_up(dp->hw, dptx_power_on_delay_ms);
	if (ret)
		goto err_power;

	ret = dptx_read_sink_caps(dp);
	if (ret)
		goto err_power;

	ret = dptx_train_loop(dp);
	if (ret)
		goto err_power;

	dp->hw->ops->core_enable(dp->hw, 0, true);

	return 0;

err_power:
	dp->hw->ops->dpcd_power_down(dp->hw, dptx_get_hpd_state(dp));
	phy_power_off(dp->phy);
err:
	dp->state &= ~DPTX_STATE_READY;
	return ret;
}

static int dptx_core_off(struct dptx_dev *dp)
{
	if (!(dp->state & DPTX_STATE_READY))
		return 0;

	dp->hw->ops->dpcd_power_down(dp->hw, dptx_get_hpd_state(dp));

	phy_power_off(dp->phy);
	dp->hw->ops->core_enable(dp->hw, 0, false);

	dp->state &= ~DPTX_STATE_READY;

	return 0;
}

static int dptx_host_reset(struct dptx_dev *dp)
{
	int ret;

	dp->hw->ops->reset(dp->hw, true);
	usleep_range(10, 20);
	dp->hw->ops->reset(dp->hw, false);
	if (dp->soc_data->host_config)
		dp->soc_data->host_config(dp->soc_priv);

	ret = phy_reset(dp->phy);
	if (ret)
		return ret;

	usleep_range(100, 200);
	dp->hw->ops->host_enable(dp->hw, true);

	ret = phy_init(dp->phy);
	if (ret) {
		dp->hw->ops->host_enable(dp->hw, false);
		return ret;
	}

	return 0;
}

static int dptx_host_init(struct dptx_dev *dp)
{
	int ret;

	if (dp->state & DPTX_STATE_INITIALIZED)
		return 0;

	ret = dp->hw->ops->apb_clock(dp->hw, true);
	if (ret)
		return ret;

	ret = dptx_host_reset(dp);
	if (ret) {
		dp->hw->ops->apb_clock(dp->hw, false);
		return ret;
	}

	drm_dp_dpcd_set_powered(&dp->hw->aux, true);
	dp->state |= DPTX_STATE_INITIALIZED;

	return 0;
}

static void dptx_host_deinit(struct dptx_dev *dp)
{
	if (dp->state & DPTX_STATE_READY)
		dptx_core_off(dp);

	dp->force_hpd = connector_status_unknown;

	if (!(dp->state & DPTX_STATE_INITIALIZED))
		return;

	drm_dp_dpcd_set_powered(&dp->hw->aux, false);

	dp->hw->ops->host_enable(dp->hw, false);
	phy_exit(dp->phy);
	dp->hw->ops->apb_clock(dp->hw, false);

	dp->state &= ~DPTX_STATE_INITIALIZED;
}

static int dptx_host_resume(struct dptx_dev *dp)
{
	int ret;

	if (!(dp->state & DPTX_STATE_SUSPENDED))
		return 0;

	ret = dptx_host_init(dp);
	if (ret)
		return ret;

	if (dp->irq_suspended) {
		enable_irq(dp->irq);
		dp->irq_suspended = false;
	}

	dp->state &= ~DPTX_STATE_SUSPENDED;
	return 0;
}

static int dptx_handle_connect(struct dptx_dev *dp)
{
	int ret;

	if (dp->state & DPTX_STATE_SUSPENDED)
		return 0;

	ret = dptx_read_sink_caps(dp);
	if (ret) {
		dp->state &= ~DPTX_STATE_CONNECTED;
		return ret;
	}

	dp->state |= DPTX_STATE_CONNECTED;

	return 0;
}

static enum drm_connector_status dptx_ret_to_status(int ret)
{
	if (ret == -EBUSY)
		return connector_status_unknown;
	if (ret)
		return connector_status_disconnected;

	return connector_status_connected;
}

static bool dptx_check_oob_sink(struct dptx_dev *dp)
{
	if (!dp->oob_hpd ||
	    dp->force_hpd != connector_status_unknown ||
	    phy_get_mode(dp->phy) != PHY_MODE_DP)
		return false;

	/*
	 * A USB-C dock may answer both DPCD and EDID with its output empty.
	 * Recover the Alt Mode HPD level if the connector missed the initial
	 * notification, including a display connected before boot.
	 */
	if (dp->next_bridge &&
	    typec_dp_get_hpd(of_fwnode_handle(dp->next_bridge->of_node)) == 0)
		return false;

	if (!dp->hw->ops->sink_present(dp->hw))
		return false;

	dp->force_hpd = connector_status_connected;

	return true;
}

static int dptx_detect_locked(struct dptx_dev *dp)
{
	if (dp->released)
		return -ENODEV;

	if (dp->state & DPTX_STATE_SUSPENDED)
		return -EBUSY;

	if (!(dp->state & DPTX_STATE_INITIALIZED)) {
		dev_warn_once(dp->dev, "detect with uninitialized host\n");
		return -ENODEV;
	}

	if (!dptx_get_hpd_state(dp) && !dptx_check_oob_sink(dp)) {
		/* Keep an explicit HPD low even while the mux stays in DP. */
		dp->state &= ~DPTX_STATE_CONNECTED;
		return -ENODEV;
	}

	return dptx_handle_connect(dp);
}

static int dptx_detect(struct dptx_dev *dp)
{
	guard(mutex)(&dp->lock);

	return dptx_detect_locked(dp);
}

static enum drm_connector_status dptx_detect_status(struct dptx_dev *dp)
{
	return dptx_ret_to_status(dptx_detect(dp));
}

static void dptx_notify_hpd(struct dptx_dev *dp,
			    enum drm_connector_status status)
{
	WRITE_ONCE(dp->notify_task, current);
	drm_bridge_hpd_notify(&dp->bridge, status);
	WRITE_ONCE(dp->notify_task, NULL);
}

static bool dptx_hpd_work_aborted(struct dptx_dev *dp)
{
	return dp->hpd_stopped ||
	       !dp->attached ||
	       !dptx_regs_accessible(dp);
}

static bool dptx_hpd_wait_aborted(struct dptx_dev *dp)
{
	guard(mutex)(&dp->lock);

	return dptx_hpd_work_aborted(dp) || !dptx_get_hpd_state(dp);
}

static bool dptx_phy_dp_mode_ready(struct dptx_dev *dp)
{
	if (phy_get_mode(dp->phy) == PHY_MODE_DP) {
		dp->phy_dp_tries = 0;
		return true;
	}

	if (dptx_hpd_wait_aborted(dp) ||
	    ++dp->phy_dp_tries > DP_HPD_MAX_TRIES) {
		dp->phy_dp_tries = 0;
		dev_dbg(dp->dev, "PHY did not enter DP mode\n");
		return false;
	}

	queue_delayed_work(system_freezable_wq, &dp->hpd_event_work,
			   msecs_to_jiffies(100));

	return false;
}

static void dptx_hpd_event_work_func(struct work_struct *work)
{
	struct dptx_dev *dp = container_of(work, struct dptx_dev,
					 hpd_event_work.work);
	enum drm_connector_status status;
	bool hpd;

	scoped_guard(mutex, &dp->lock) {
		if (dptx_hpd_work_aborted(dp))
			return;

		hpd = dptx_get_hpd_state(dp);
	}

	if (hpd && dp->oob_hpd && !dptx_phy_dp_mode_ready(dp))
		return;

	scoped_guard(mutex, &dp->lock) {
		if (dptx_hpd_work_aborted(dp))
			return;

		status = dptx_ret_to_status(dptx_detect_locked(dp));
	}

	if (dp->bridge.dev)
		dptx_notify_hpd(dp, status);
}

static void dptx_hpd_irq_work_func(struct work_struct *work)
{
	struct dptx_dev *dp = container_of(work, struct dptx_dev,
					 hpd_irq_work.work);

	guard(mutex)(&dp->lock);

	if (dp->hpd_stopped ||
	    !dptx_regs_accessible(dp) ||
	    !(dp->state & DPTX_STATE_ENABLED) ||
	    !dptx_get_hpd_state(dp))
		return;

	if (dp->hw->ops->link_status(dp->hw, dp->mode.lane_cnt) > 0)
		dptx_train_loop(dp);
}

static bool dptx_deferred_hotplug_pending(struct dptx_dev *dp)
{
	return !dptx_hpd_work_aborted(dp) &&
	       !dp->released &&
	       dp->force_hpd == connector_status_unknown;
}

/*
 * Replay a plug that happened before the connector existed. A USB-C combo
 * PHY does not wire HPD to this controller, so a sink plugged in early
 * never raises HPD_EVENT; replay it once the PHY is in DP mode and AUX
 * answers. A native DP port whose HPD pin is already asserted is caught by
 * the state check below and detected the same way; the rest of that port's
 * hotplugs come from the HPD interrupt.
 */
static void dptx_replay_deferred_hotplug(struct dptx_dev *dp)
{
	guard(mutex)(&dp->lock);

	if (!dptx_deferred_hotplug_pending(dp))
		return;

	if (!dptx_get_hpd_state(dp) && !dptx_check_oob_sink(dp))
		return;

	queue_delayed_work(system_freezable_wq, &dp->hpd_event_work, 0);
}

static irqreturn_t dptx_irq_handler(int irq, void *data)
{
	struct dptx_dev *dp = data;

	return dp->hw->ops->irq(dp->hw);
}

static void dptx_queue_hpd_event(void *data)
{
	struct dptx_dev *dp = data;

	if (!READ_ONCE(dp->hpd_stopped))
		queue_delayed_work(system_freezable_wq, &dp->hpd_event_work, 0);
}

static void dptx_queue_hpd_irq(void *data)
{
	struct dptx_dev *dp = data;

	if (!READ_ONCE(dp->hpd_stopped))
		queue_delayed_work(system_freezable_wq, &dp->hpd_irq_work, 0);
}

static void dptx_irq_off(struct dptx_dev *dp)
{
	if (dp->irq_suspended)
		return;

	disable_irq(dp->irq);
	dp->irq_suspended = true;
}

static void dptx_cancel_hpd_works(struct dptx_dev *dp)
{
	cancel_delayed_work_sync(&dp->hpd_irq_work);
	cancel_delayed_work_sync(&dp->hpd_event_work);
}

static void dptx_quiesce_hpd(struct dptx_dev *dp)
{
	scoped_guard(mutex, &dp->lock) {
		WRITE_ONCE(dp->hpd_stopped, true);

		if (!dp->released)
			synchronize_irq(dp->irq);
	}

	dptx_cancel_hpd_works(dp);
}

static int dptx_pm_prepare(struct dptx_dev *dp, bool shutdown)
{
	scoped_guard(mutex, &dp->lock) {
		dptx_irq_off(dp);
		dp->state |= DPTX_STATE_SUSPENDED;
		if (shutdown)
			dp->state |= DPTX_STATE_SHUTDOWN;
	}

	dptx_cancel_hpd_works(dp);

	scoped_guard(mutex, &dp->lock) {
		if (shutdown)
			dptx_stop_streams(dp);
		if (!dp->active_stream_cnt)
			dptx_host_deinit(dp);
		dp->state &= ~DPTX_STATE_CONNECTED;
	}

	return 0;
}

static int dptx_pm_complete(struct dptx_dev *dp)
{
	bool replay = false;
	int ret;

	scoped_guard(mutex, &dp->lock) {
		ret = dptx_host_resume(dp);
		if (!ret)
			replay = !dp->hpd_stopped && dp->attached;
	}

	if (ret)
		return ret;

	if (replay) {
		dp->ops->replay_deferred_hotplug(dp);

		scoped_guard(mutex, &dp->lock) {
			if (!dptx_hpd_work_aborted(dp))
				queue_delayed_work(system_freezable_wq,
						   &dp->hpd_event_work, 0);
		}
	}

	return 0;
}

static int dptx_prepare(struct dptx_dev *dp)
{
	int ret;

	guard(mutex)(&dp->lock);

	if (dp->released ||
	    (dp->state & (DPTX_STATE_SUSPENDED | DPTX_STATE_SHUTDOWN)))
		return -ENODEV;

	if (dp->state & DPTX_STATE_ENABLED)
		return 0;

	if (!(dp->state & DPTX_STATE_INITIALIZED)) {
		ret = dptx_host_init(dp);
		if (ret)
			return ret;
	} else if (dp->state & DPTX_STATE_READY) {
		/* core_on() finished, but the stream never became ENABLED. */
		dptx_core_off(dp);
	}

	if (!dptx_get_hpd_state(dp) && !dptx_check_oob_sink(dp))
		return -ENODEV;

	return dptx_handle_connect(dp);
}

static int dptx_unprepare(struct dptx_dev *dp)
{
	if (dp->active_stream_cnt)
		return 0;

	if (!(dp->state & (DPTX_STATE_ENABLED | DPTX_STATE_READY)))
		return 0;

	dptx_core_off(dp);

	/* dptx_pm_prepare() may have run before this suspend-time commit. */
	if (dp->state & DPTX_STATE_SUSPENDED)
		dptx_host_deinit(dp);

	dp->state &= ~DPTX_STATE_ENABLED;

	return 0;
}

static int dptx_encoder_enable(struct dptx_dev *dp, unsigned int stream_id,
			       int enable)
{
	int ret;

	guard(mutex)(&dp->lock);

	if (enable) {
		if (!dptx_regs_accessible(dp) ||
		    !(dp->state & DPTX_STATE_CONNECTED))
			return -ENODEV;

		ret = dptx_core_on(dp);
		if (ret)
			return ret;

		ret = dptx_enable(dp, stream_id);
		if (ret)
			dptx_unprepare(dp);
	} else {
		if (!(dp->state & DPTX_STATE_INITIALIZED))
			return 0;

		ret = dptx_disable(dp, stream_id);
		if (ret)
			return ret;

		ret = dptx_unprepare(dp);
	}

	return ret;
}

static int dptx_init(struct dptx_dev *dp)
{
	int ret;

	INIT_DELAYED_WORK(&dp->hpd_event_work, dptx_hpd_event_work_func);
	INIT_DELAYED_WORK(&dp->hpd_irq_work, dptx_hpd_irq_work_func);

	dp->state |= (DPTX_STATE_CONFIGURED);

	ret = dptx_host_init(dp);
	if (ret)
		goto err_configured;

	irq_set_status_flags(dp->irq, IRQ_DISABLE_UNLAZY);
	ret = devm_request_threaded_irq(dp->dev, dp->irq, NULL,
					dptx_irq_handler, IRQF_ONESHOT,
				       dev_name(dp->dev), dp);
	if (ret < 0)
		goto err_deinit;

	return 0;

err_deinit:
	irq_clear_status_flags(dp->irq, IRQ_DISABLE_UNLAZY);
	dptx_host_deinit(dp);
err_configured:
	dp->state &= ~DPTX_STATE_CONFIGURED;
	return ret;
}

static void dptx_deinit(struct dptx_dev *dp)
{
	struct device *consumer = NULL;

	scoped_guard(mutex, &dp->lock) {
		if (!(dp->state & DPTX_STATE_CONFIGURED))
			return;

		WRITE_ONCE(dp->hpd_stopped, true);
		dp->released = true;
		dptx_irq_off(dp);
	}

	dptx_cancel_hpd_works(dp);

	scoped_guard(mutex, &dp->lock) {
		dptx_stop_streams(dp);
		dptx_host_deinit(dp);
		dp->hw->ops->aux_unregister(dp->hw);
		dp->state &= ~(DPTX_STATE_CONFIGURED);
		consumer = dp->link_consumer;
		dp->link_consumer = NULL;
	}

	if (consumer)
		device_link_remove(consumer, dp->dev);
}

static void dptx_dev_release(void *res)
{
	struct dptx_dev *dp = res;

	dptx_deinit(dp);
}

static int dptx_get_irq(struct dptx_dev *dp)
{
	int ret;

	ret = of_irq_get(dp->dev->of_node, 0);
	if (ret <= 0)
		return dev_err_probe(dp->dev, ret ?: -EINVAL,
				     "failed to get irq\n");

	dp->irq = ret;

	return 0;
}

static const struct dptx_ops dptx_impl_ops = {
	.detect				= dptx_detect,
	.detect_status			= dptx_detect_status,
	.prepare			= dptx_prepare,
	.unprepare			= dptx_unprepare,
	.encoder_enable			= dptx_encoder_enable,
	.mode_configure			= dptx_mode_configure,
	.replay_deferred_hotplug	= dptx_replay_deferred_hotplug,
	.quiesce_hpd			= dptx_quiesce_hpd,
};

struct dptx_dev *trilinear_dptx_probe(struct device *dev,
				      const struct dptx_plat_data *soc_data,
				      void *priv)
{
	struct dptx_dev *dp;
	struct dp_hw *hw;
	struct device_node *remote __free(device_node) = NULL;
	int ret;

	if (!soc_data || !soc_data->max_bw_code)
		return ERR_PTR(-EINVAL);

	dp = dptx_bridge_alloc(dev);
	if (IS_ERR(dp))
		return dp;

	mutex_init(&dp->lock);

	dp->dev = dev;

	dp->phy = devm_phy_get(dev, NULL);
	if (IS_ERR(dp->phy))
		return ERR_PTR(dev_err_probe(dev, PTR_ERR(dp->phy),
					     "failed to get dp phy\n"));

	hw = dptx_hw_init(dev, dp, soc_data->num_stream_clks,
			  dptx_queue_hpd_event, dptx_queue_hpd_irq);
	if (IS_ERR(hw))
		return ERR_CAST(hw);

	dp->hw = hw;
	hw->aux_clock_mhz = soc_data->aux_clock_mhz;
	hw->phy_ready_in_configure = soc_data->phy_ready_in_configure;
	hw->aux_set_tx = soc_data->aux_set_tx;
	hw->aux_priv = priv;

	dp->soc_data = soc_data;
	dp->oob_hpd = soc_data->oob_hpd;
	dp->soc_priv = priv;
	dp->ops = &dptx_impl_ops;
	dp->force_hpd = connector_status_unknown;
	dp->state = DPTX_STATE_DISCONNECTED;
	dp->pixel_per_cycle = 1;

	ret = dptx_get_irq(dp);
	if (ret)
		return ERR_PTR(ret);

	dp->link_max_lanes = DPTX_MAX_LANES;
	dp->link_max_rate =
		drm_dp_bw_code_to_link_rate(soc_data->max_bw_code);

	ret = dptx_init(dp);
	if (ret)
		return ERR_PTR(ret);

	dp->bridge.of_node = dev->of_node;
	dp->bridge.ops = DRM_BRIDGE_OP_DETECT | DRM_BRIDGE_OP_MODES;
	dp->bridge.type = DRM_MODE_CONNECTOR_DisplayPort;
	dp->bridge.ddc = &dp->hw->aux.ddc;
	dp->bridge.ycbcr_420_allowed = true;
	if (soc_data->audio) {
		dp->bridge.ops |= DRM_BRIDGE_OP_DP_AUDIO;
		dp->bridge.hdmi_audio_dev = dev;
		dp->bridge.hdmi_audio_max_i2s_playback_channels = 2;
		dp->bridge.hdmi_audio_dai_port = -1;
	}

	remote = of_graph_get_remote_node(dev->of_node, 1, 0);
	if (remote && remote != dp->phy->dev.of_node) {
		dp->next_bridge = of_drm_find_and_get_bridge(remote);
		if (!dp->next_bridge) {
			dptx_deinit(dp);
			return ERR_PTR(-EPROBE_DEFER);
		}
	}

	if (!dp->next_bridge ||
	    !(dp->next_bridge->ops & DRM_BRIDGE_OP_DETECT))
		dp->bridge.ops |= DRM_BRIDGE_OP_HPD;

	ret = devm_drm_bridge_add(dev, &dp->bridge);
	if (ret) {
		dptx_deinit(dp);
		return ERR_PTR(ret);
	}

	ret = devm_add_action_or_reset(dev, dptx_dev_release, dp);
	if (ret)
		return ERR_PTR(ret);

	return dp;
}
EXPORT_SYMBOL_GPL(trilinear_dptx_probe);

int trilinear_dptx_suspend(struct dptx_dev *dp)
{
	if (!dp)
		return 0;

	return dptx_pm_prepare(dp, false);
}
EXPORT_SYMBOL_GPL(trilinear_dptx_suspend);

int trilinear_dptx_resume(struct dptx_dev *dp)
{
	if (!dp)
		return 0;

	return dptx_pm_complete(dp);
}
EXPORT_SYMBOL_GPL(trilinear_dptx_resume);

void trilinear_dptx_remove(struct dptx_dev *dp)
{
	if (!dp)
		return;

	dptx_deinit(dp);
}
EXPORT_SYMBOL_GPL(trilinear_dptx_remove);

void trilinear_dptx_shutdown(struct dptx_dev *dp)
{
	if (!dp)
		return;

	dptx_pm_prepare(dp, true);
}
EXPORT_SYMBOL_GPL(trilinear_dptx_shutdown);

MODULE_AUTHOR("Luo Liu <Luo.Liu@cixtech.com>");
MODULE_AUTHOR("Wuyi Shen <wuyi.shen@cixtech.com>");
MODULE_DESCRIPTION("DisplayPort transmitter bridge driver");
MODULE_LICENSE("GPL");
