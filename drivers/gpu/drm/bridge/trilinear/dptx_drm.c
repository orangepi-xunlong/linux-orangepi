// SPDX-License-Identifier: GPL-2.0-only
/*
 * DisplayPort DRM bridge helpers
 *
 * Copyright 2026 Cix Technology Group Co., Ltd.
 */

#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/math64.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <sound/hdmi-codec.h>

#include <drm/drm_atomic.h>
#include <drm/drm_atomic_state_helper.h>
#include <drm/drm_bridge.h>
#include <drm/drm_edid.h>
#include <drm/drm_print.h>

#include "dptx.h"
#include "dptx_drm.h"

#define DPTX_MIN_H_BACKPORCH 12
#define DPTX_MIN_BPP		(6 * 3)

struct fmt_prio_entry {
	int format;
	int bpc;
};

/* SST: RGB -> YUV422 10 -> YUV422 8 -> RGB 6 -> YUV420 8 */
static const struct fmt_prio_entry fmt_prio[] = {
	{ DRM_OUTPUT_COLOR_FORMAT_RGB444, 0 },
	{ DRM_OUTPUT_COLOR_FORMAT_YCBCR422, 10 },
	{ DRM_OUTPUT_COLOR_FORMAT_YCBCR422, 8 },
	{ DRM_OUTPUT_COLOR_FORMAT_RGB444, 6 },
	{ DRM_OUTPUT_COLOR_FORMAT_YCBCR420, 8 },
};

static const u8 dp_common_link_bw[] = {
	DP_LINK_BW_1_62,
	DP_LINK_BW_2_7,
	DP_LINK_BW_5_4,
	DP_LINK_BW_8_1,
};

static enum drm_connector_status dptx_bridge_detect(struct drm_bridge *bridge,
						    struct drm_connector *connector)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);
	enum drm_connector_status status;

	status = dp->ops->detect_status(dp);
	WRITE_ONCE(dp->detect_task, current);

	return status;
}

static void dptx_hpd_notify(struct dptx_dev *dp,
			    enum drm_connector_status hpd_state)
{
	if (READ_ONCE(dp->detect_task) == current) {
		WRITE_ONCE(dp->detect_task, NULL);
		return;
	}

	if (READ_ONCE(dp->notify_task) == current) {
		WRITE_ONCE(dp->notify_task, NULL);
		return;
	}

	if (!dp->oob_hpd)
		return;

	guard(mutex)(&dp->lock);

	if (dp->hpd_stopped ||
	    hpd_state == connector_status_unknown)
		return;

	dp->force_hpd = hpd_state;

	if (!(dp->state & DPTX_STATE_SUSPENDED)) {
		queue_delayed_work(system_freezable_wq, &dp->hpd_event_work, 0);
		if (hpd_state == connector_status_connected)
			queue_delayed_work(system_freezable_wq,
					   &dp->hpd_irq_work,
					   msecs_to_jiffies(20));
	}
}

static void dptx_bridge_hpd_notify(struct drm_bridge *bridge,
				   struct drm_connector *connector,
				   enum drm_connector_status status)
{
	dptx_hpd_notify(bridge_to_dp(bridge), status);
}

static int dptx_bridge_get_modes(struct drm_bridge *bridge,
				 struct drm_connector *connector)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);
	const struct drm_edid *edid;
	struct drm_display_mode *mode;
	int ret;

	scoped_guard(mutex, &dp->lock) {
		if (dp->released ||
		    (dp->state & DPTX_STATE_SUSPENDED) ||
		    !(dp->state & DPTX_STATE_INITIALIZED) ||
		    !(dp->state & DPTX_STATE_CONNECTED))
			return 0;

		edid = drm_edid_read(connector);
	}

	if (edid) {
		drm_edid_connector_update(connector, edid);
		ret = drm_edid_connector_add_modes(connector);
		drm_edid_free(edid);

		return ret;
	}

	drm_edid_connector_update(connector, NULL);

	scoped_guard(mutex, &dp->lock) {
		if (dp->released || !(dp->state & DPTX_STATE_CONNECTED))
			return 0;

		mode = drm_dp_downstream_mode(connector->dev, dp->hw->dpcd,
					      dp->hw->downstream_ports);
	}
	if (!mode)
		return 0;

	drm_mode_probed_add(connector, mode);

	return 1;
}

static u32 dptx_pick_ppc(const struct drm_display_mode *mode,
			 enum dp_pixelformat format)
{
	if (mode->clock > DPTX_MAX_FREQ &&
	    mode->clock < DPTX_MAX_FREQ * 2 &&
	    format != DP_PIXELFORMAT_YUV420)
		return 2;

	return 1;
}

static bool dptx_adjust_mode(const struct drm_display_mode *mode,
			     struct drm_display_mode *adjusted_mode)
{
	u64 clock;
	u32 htotal;
	int diff = mode->htotal - mode->hsync_end;

	if (diff < DPTX_MIN_H_BACKPORCH) {
		htotal = mode->htotal + DPTX_MIN_H_BACKPORCH - diff;
		if (htotal > U16_MAX)
			return false;

		clock = div_u64(mul_u32_u32(mode->clock, htotal),
				mode->htotal);
		if (clock > INT_MAX)
			return false;

		adjusted_mode->htotal = htotal;
		adjusted_mode->clock = clock;
	}

	adjusted_mode->flags &= ~(DRM_MODE_FLAG_PVSYNC | DRM_MODE_FLAG_NVSYNC);
	if (mode->flags & DRM_MODE_FLAG_PVSYNC)
		adjusted_mode->flags |= DRM_MODE_FLAG_NVSYNC;
	else
		adjusted_mode->flags |= DRM_MODE_FLAG_PVSYNC;

	adjusted_mode->flags &= ~(DRM_MODE_FLAG_PHSYNC | DRM_MODE_FLAG_NHSYNC);
	if (mode->flags & DRM_MODE_FLAG_PHSYNC)
		adjusted_mode->flags |= DRM_MODE_FLAG_NHSYNC;
	else
		adjusted_mode->flags |= DRM_MODE_FLAG_PHSYNC;

	return true;
}

static enum drm_mode_status
dptx_bridge_mode_valid(struct drm_bridge *bridge,
		       const struct drm_display_info *info,
		       const struct drm_display_mode *mode)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);
	struct drm_display_mode adjusted;
	int max_lanes;
	int max_rate;
	u32 pixel_per_cycle;
	int bpc = info->bpc ? info->bpc : 8;
	int minbpp = DPTX_MIN_BPP;
	bool vsc_supported;
	bool can_420;

	adjusted = *mode;
	if (!dptx_adjust_mode(mode, &adjusted))
		return MODE_H_ILLEGAL;

	scoped_guard(mutex, &dp->lock) {
		max_lanes = dp->link_max_lanes;
		max_rate = dp->link_max_rate;
		vsc_supported = dp->hw->ops->vsc_supported(dp->hw);
	}

	pixel_per_cycle = dptx_pick_ppc(&adjusted, DP_PIXELFORMAT_RGB);

	can_420 = drm_mode_is_420(info, mode) && bridge->ycbcr_420_allowed &&
		  vsc_supported;

	if (drm_mode_is_420_only(info, mode)) {
		if (!can_420 || bpc < 8)
			return MODE_NO_420;

		minbpp = 8 * 3 / 2;
		pixel_per_cycle = 1;
	} else if (bpc >= 8 && can_420 && adjusted.clock <= DPTX_MAX_FREQ) {
		minbpp = 8 * 3 / 2;
	} else if (bpc >= 8 &&
		   info->color_formats &
		   BIT(DRM_OUTPUT_COLOR_FORMAT_YCBCR422)) {
		minbpp = 8 * 2;
	}

	if (pixel_per_cycle == 1 && adjusted.clock > DPTX_MAX_FREQ) {
		drm_mode_debug_printmodeline(mode);
		return MODE_CLOCK_HIGH;
	}

	if (adjusted.clock > DPTX_MAX_RATE(max_rate, max_lanes, minbpp)) {
		drm_mode_debug_printmodeline(mode);
		return MODE_CLOCK_HIGH;
	}

	return MODE_OK;
}

static bool dptx_bt2020_colorspace(const struct drm_connector_state *state)
{
	return state->colorspace >= DRM_MODE_COLORIMETRY_BT2020_CYCC &&
	       state->colorspace <= DRM_MODE_COLORIMETRY_BT2020_YCC;
}

static int dptx_cal_bpc(struct drm_connector_state *connector_state,
			int format, int bpc)
{
	struct drm_connector *connector = connector_state->connector;
	int max_bpc = connector->display_info.bpc ?: 8;

	if (connector->max_bpc_property)
		max_bpc = min(max_bpc, connector_state->max_requested_bpc);

	if (dptx_bt2020_colorspace(connector_state))
		max_bpc = min(max_bpc, 10);

	bpc = min(bpc, max_bpc);

	if (bpc >= 16)
		bpc = 16;
	else if (bpc >= 12)
		bpc = 12;
	else if (bpc >= 10)
		bpc = 10;
	else if (bpc >= 8)
		bpc = 8;
	else if (bpc >= 6)
		bpc = 6;
	else
		return -EINVAL;

	if (bpc < 8 && format != DRM_OUTPUT_COLOR_FORMAT_RGB444)
		return -EINVAL;

	return bpc;
}

static int dptx_cal_bpp(struct dptx_dev *dp, int bpc, int format)
{
	int bpp = bpc * 3;

	switch (format) {
	case DRM_OUTPUT_COLOR_FORMAT_RGB444:
	case DRM_OUTPUT_COLOR_FORMAT_YCBCR444:
		bpp = bpc * 3;
		break;
	case DRM_OUTPUT_COLOR_FORMAT_YCBCR422:
		bpp = bpc * 2;
		break;
	case DRM_OUTPUT_COLOR_FORMAT_YCBCR420:
		bpp = bpc * 3 / 2;
		break;
	default:
		dev_warn(dp->dev, "invalid color format %d\n", format);
	}
	return bpp;
}

static int compute_available_clock_rate(struct dptx_dev *dp,
					struct drm_connector_state *conn_state,
					int suggest_bpc, int clock,
					int color_format, int *rt_bpc,
					int *rt_bpp)
{
	int max_lanes = dp->link_max_lanes;
	int max_rate = dp->link_max_rate;
	int rate;
	int bpc;
	int bpp;

	bpc = dptx_cal_bpc(conn_state, color_format, suggest_bpc);
	if (bpc < 0)
		return bpc;
	bpp = dptx_cal_bpp(dp, bpc, color_format);
	rate = DPTX_MAX_RATE(max_rate, max_lanes, bpp);

	if (clock <= rate) {
		*rt_bpc = bpc;
		*rt_bpp = bpp;

		return 0;
	}

	return -EINVAL;
}

/*
 * @mode still has the CEA timings and sync flags. adjusted_mode has had
 * its polarities inverted, so it no longer matches a VIC.
 */
static bool dptx_format_ok(struct dptx_dev *dp,
			   const struct drm_display_info *info,
			   const struct drm_display_mode *mode,
			   const struct drm_display_mode *adjusted_mode,
			   int info_formats, int format,
			   bool ycbcr_420_allowed)
{
	if (format == DRM_OUTPUT_COLOR_FORMAT_YCBCR420) {
		if (!ycbcr_420_allowed)
			return false;

		if (!dp->hw->ops->vsc_supported(dp->hw))
			return false;

		/*
		 * Y420VDB sets the sink-wide 420 bit for every mode. This
		 * VIC has to be 420-only or 420-also. 420 is one pixel
		 * per cycle.
		 */
		if (!drm_mode_is_420(info, mode))
			return false;

		return adjusted_mode->clock <= DPTX_MAX_FREQ;
	}

	if (drm_mode_is_420_only(info, mode))
		return false;

	if (adjusted_mode->clock >= DPTX_MAX_FREQ * 2)
		return false;

	return info_formats & BIT(format);
}

static int dptx_pick_format_bpc(struct dptx_dev *dp,
				struct drm_connector_state *conn_state,
				const struct drm_display_mode *mode,
				struct drm_display_mode *adjusted_mode,
				int info_formats, int suggest_bpc,
				int *color_format, int *bpc, int *bpp)
{
	struct drm_display_info *info =
		&conn_state->connector->display_info;
	bool ycbcr_420_allowed = conn_state->connector->ycbcr_420_allowed;
	int curr_bpc;
	int format;
	int i;

	for (i = 0; i < ARRAY_SIZE(fmt_prio); i++) {
		format = fmt_prio[i].format;
		curr_bpc = fmt_prio[i].bpc ? fmt_prio[i].bpc : suggest_bpc;

		if (!dptx_format_ok(dp, info, mode, adjusted_mode,
				    info_formats, format, ycbcr_420_allowed))
			continue;

		/*
		 * First entry (RGB): prefer 10bit before falling back to
		 * suggest_bpc, and step down to 8bit before giving up on RGB.
		 * BT.2020 also tries 10 first when suggest_bpc is lower.
		 * The DPU always outputs RGB, so a lower RGB depth is still
		 * preferable to a converted YUV format.
		 */
		if (i == 0) {
			bool try_10 = suggest_bpc > 10 ||
				      (dptx_bt2020_colorspace(conn_state) &&
				       suggest_bpc < 10);

			if (try_10 &&
			    !compute_available_clock_rate(dp, conn_state, 10,
							  adjusted_mode->clock,
							  format, bpc, bpp)) {
				if (color_format)
					*color_format = format;
				return 0;
			}

			if (suggest_bpc <= 10 &&
			    !compute_available_clock_rate(dp, conn_state,
							  suggest_bpc,
							  adjusted_mode->clock,
							  format, bpc, bpp)) {
				if (color_format)
					*color_format = format;
				return 0;
			}

			if (suggest_bpc > 8 &&
			    !compute_available_clock_rate(dp, conn_state, 8,
							  adjusted_mode->clock,
							  format, bpc, bpp)) {
				if (color_format)
					*color_format = format;
				return 0;
			}

			continue;
		}

		if (!compute_available_clock_rate(dp, conn_state, curr_bpc,
						  adjusted_mode->clock,
						  format, bpc, bpp)) {
			if (color_format)
				*color_format = format;
			return 0;
		}
	}

	return -EINVAL;
}

static enum dp_pixelformat dptx_drm_format_to_dp(int color_format)
{
	switch (color_format) {
	case DRM_OUTPUT_COLOR_FORMAT_YCBCR444:
		return DP_PIXELFORMAT_YUV444;
	case DRM_OUTPUT_COLOR_FORMAT_YCBCR422:
		return DP_PIXELFORMAT_YUV422;
	case DRM_OUTPUT_COLOR_FORMAT_YCBCR420:
		return DP_PIXELFORMAT_YUV420;
	default:
		return DP_PIXELFORMAT_RGB;
	}
}

static int dptx_pick_link_rate(struct dptx_dev *dp,
			       struct drm_display_mode *adjusted_mode,
			       int bpp)
{
	int max_rate = dp->link_max_rate;
	int link_rate = max_rate;
	int rate;
	int i;

	for (i = 0; i < ARRAY_SIZE(dp_common_link_bw); i++) {
		rate = drm_dp_bw_code_to_link_rate(dp_common_link_bw[i]);
		if (rate > max_rate)
			break;
		if (dptx_get_lanes(dp, rate, adjusted_mode->clock, bpp)) {
			link_rate = rate;
			break;
		}
	}

	return link_rate;
}

static int dptx_pick_config(struct dptx_dev *dp,
			    struct drm_connector_state *conn_state,
			    const struct drm_display_mode *mode,
			    struct drm_display_mode *adjusted_mode,
			    int *color_format, int *bpc, int *bpp)
{
	struct drm_display_info *info = &conn_state->connector->display_info;
	u32 color_formats = info->color_formats;
	int suggest_bpc;

	color_formats |= BIT(DRM_OUTPUT_COLOR_FORMAT_RGB444);

	/* bpc 0 is unspecified. Start at 8, and never below 6. */
	suggest_bpc = info->bpc ? info->bpc : 8;
	if (suggest_bpc < 6)
		suggest_bpc = 6;

	return dptx_pick_format_bpc(dp, conn_state, mode, adjusted_mode,
				      color_formats, suggest_bpc,
				      color_format, bpc, bpp);
}

static int dptx_bridge_mode_set(struct dptx_dev *dp,
				struct drm_crtc_state *crtc_state,
				struct drm_connector_state *conn_state)
{
	struct drm_display_mode *adjusted_mode = &crtc_state->adjusted_mode;
	int color_format;
	int link_rate;
	int bw_code;
	int bpc;
	int bpp;
	int ret;

	ret = dp->ops->detect(dp);
	if (ret)
		return ret;

	guard(mutex)(&dp->lock);

	if (dp->released)
		return -ENODEV;

	ret = dptx_pick_config(dp, conn_state, &crtc_state->mode,
			       adjusted_mode, &color_format, &bpc, &bpp);
	if (ret)
		return ret;

	dp->config.format = dptx_drm_format_to_dp(color_format);
	dp->config.colorspace = conn_state->colorspace;
	dp->config.content_type = conn_state->content_type;
	dp->config.bpc = bpc;
	dp->config.bpp = bpp;
	drm_mode_copy(&dp->adjusted_mode, adjusted_mode);
	dp->pixel_per_cycle = dptx_pick_ppc(adjusted_mode, dp->config.format);

	link_rate = dptx_pick_link_rate(dp, adjusted_mode, bpp);
	bw_code = drm_dp_link_rate_to_bw_code(link_rate);

	ret = dp->ops->mode_configure(dp, adjusted_mode->clock, bw_code,
				      bpp, false);
	if (ret)
		return ret;

	dev_dbg(dp->dev,
		"%dx%d@%d fmt=%d bpc=%d bpp=%d link=%u lanes=%u ppc=%u\n",
		adjusted_mode->hdisplay, adjusted_mode->vdisplay,
		drm_mode_vrefresh(adjusted_mode), dp->config.format,
		bpc, bpp, bw_code, dp->mode.lane_cnt,
		dp->pixel_per_cycle);

	return 0;
}

static int dptx_bridge_atomic_check(struct drm_bridge *bridge,
				    struct drm_bridge_state *bridge_state,
				    struct drm_crtc_state *crtc_state,
				    struct drm_connector_state *conn_state)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);
	int bpc;
	int bpp;
	int ret;
	bool vsc_supported;

	if (!conn_state->crtc)
		return 0;

	if (!crtc_state->enable)
		return 0;

	if (!dptx_adjust_mode(&crtc_state->mode, &crtc_state->adjusted_mode))
		return -EINVAL;

	scoped_guard(mutex, &dp->lock) {
		ret = dptx_pick_config(dp, conn_state, &crtc_state->mode,
				       &crtc_state->adjusted_mode,
				       NULL, &bpc, &bpp);
		vsc_supported = dp->hw->ops->vsc_supported(dp->hw);
	}
	if (ret)
		return ret;

	if (vsc_supported) {
		const struct drm_connector_state *old_conn_state;

		old_conn_state =
			drm_atomic_get_old_connector_state(bridge_state->base.state,
							   conn_state->connector);
		if (old_conn_state &&
		    old_conn_state->colorspace != conn_state->colorspace) {
			crtc_state->mode_changed = true;

			ret = drm_atomic_add_affected_planes(bridge_state->base.state,
							     crtc_state->crtc);
			if (ret)
				return ret;
		}
	}

	return 0;
}

static void
dptx_bridge_atomic_enable(struct drm_bridge *bridge,
			  struct drm_atomic_commit *state)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);
	struct drm_connector_state *conn_state;
	struct drm_crtc_state *crtc_state;
	struct drm_connector *connector;
	int ret;

	connector = drm_atomic_get_new_connector_for_encoder(state,
							     bridge->encoder);
	if (!connector)
		return;

	conn_state = drm_atomic_get_new_connector_state(state, connector);
	if (!conn_state || !conn_state->crtc)
		return;

	crtc_state = drm_atomic_get_new_crtc_state(state, conn_state->crtc);
	if (!crtc_state)
		return;

	ret = dp->ops->prepare(dp);
	if (ret) {
		if (ret != -ENODEV)
			drm_err(bridge->dev, "failed to prepare DP output: %d\n",
				ret);
		return;
	}

	ret = dptx_bridge_mode_set(dp, crtc_state, conn_state);
	if (ret) {
		drm_err(bridge->dev, "failed to set DP mode: %d\n", ret);
		goto err_unprepare;
	}

	ret = dp->ops->encoder_enable(dp, 0, true);
	if (ret) {
		drm_err(bridge->dev, "failed to enable DP output: %d\n", ret);
		goto err_unprepare;
	}

	return;

err_unprepare:
	mutex_lock(&dp->lock);
	dp->ops->unprepare(dp);
	mutex_unlock(&dp->lock);
}

static void
dptx_bridge_atomic_disable(struct drm_bridge *bridge,
			   struct drm_atomic_commit *state)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);

	dp->ops->encoder_enable(dp, 0, false);
}

static void dptx_bridge_detach(struct drm_bridge *bridge);

static int dptx_bridge_attach(struct drm_bridge *bridge,
			      struct drm_encoder *encoder,
			      enum drm_bridge_attach_flags flags)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);
	struct device_link *link;
	int ret;

	if (!(flags & DRM_BRIDGE_ATTACH_NO_CONNECTOR))
		return -EINVAL;

	scoped_guard(mutex, &dp->lock) {
		if (dp->released) {
			ret = -ENODEV;
		} else {
			ret = dp->hw->ops->aux_register(dp->hw, bridge->dev);
			if (!ret) {
				link = device_link_add(bridge->dev->dev,
						       dp->dev,
						       DL_FLAG_STATELESS);
				if (link) {
					dp->link_consumer = bridge->dev->dev;
					WRITE_ONCE(dp->hpd_stopped, false);
					dp->attached = true;
				} else {
					dp->hw->ops->aux_unregister(dp->hw);
					ret = -EINVAL;
				}
			}
		}
	}
	if (ret)
		return ret;

	if (!dp->next_bridge)
		return 0;

	ret = drm_bridge_attach(encoder, dp->next_bridge, bridge, flags);
	if (ret)
		dptx_bridge_detach(bridge);

	return ret;
}

static void dptx_bridge_hpd_enable(struct drm_bridge *bridge)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);

	dp->ops->replay_deferred_hotplug(dp);
}

static void dptx_bridge_detach(struct drm_bridge *bridge)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);
	struct device *consumer;

	/* Stop workers before the connector goes away. */
	dp->ops->quiesce_hpd(dp);

	scoped_guard(mutex, &dp->lock) {
		dp->attached = false;

		dp->hw->ops->aux_unregister(dp->hw);

		consumer = dp->link_consumer;
		dp->link_consumer = NULL;
		if (consumer)
			device_link_remove(consumer, dp->dev);
	}
}

static void dptx_bridge_destroy(struct drm_bridge *bridge)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);

	if (dp->next_bridge)
		drm_bridge_put(dp->next_bridge);

	mutex_destroy(&dp->lock);

	if (!dp->hw)
		return;

	kfree(dp->hw->aux.name);
	kfree(dp->hw);
}

static bool dptx_audio_available(struct dptx_dev *dp)
{
	lockdep_assert_held(&dp->lock);

	return (dp->state & DPTX_STATE_READY) && dp->active_stream_cnt;
}

static int dptx_bridge_audio_startup(struct drm_bridge *bridge,
				    struct drm_connector *connector)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);

	/*
	 * DP audio needs an active video stream. Reject the PCM open before
	 * clients start retrying prepare on a disconnected output.
	 */
	guard(mutex)(&dp->lock);
	return dptx_audio_available(dp) ? 0 : -ENODEV;
}

static int dptx_bridge_audio_prepare(struct drm_bridge *bridge,
				     struct drm_connector *connector,
				     struct hdmi_codec_daifmt *fmt,
				     struct hdmi_codec_params *params)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);

	guard(mutex)(&dp->lock);
	/* The stream can disappear between startup and prepare. */
	if (!dptx_audio_available(dp))
		return -ENODEV;
	if (fmt->fmt != HDMI_I2S)
		return -EINVAL;

	return dptx_hw_audio_prepare(dp->hw, params);
}

static void dptx_bridge_audio_shutdown(struct drm_bridge *bridge,
				       struct drm_connector *connector)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);

	guard(mutex)(&dp->lock);
	if (dp->state & DPTX_STATE_INITIALIZED)
		dptx_hw_audio_shutdown(dp->hw);
}

static int dptx_bridge_audio_mute(struct drm_bridge *bridge,
				  struct drm_connector *connector,
				  bool enable, int direction)
{
	struct dptx_dev *dp = bridge_to_dp(bridge);

	guard(mutex)(&dp->lock);
	if (dp->state & DPTX_STATE_READY)
		dptx_hw_audio_mute(dp->hw, enable);

	return 0;
}

static const struct drm_bridge_funcs dptx_bridge_funcs = {
	.attach = dptx_bridge_attach,
	.detach = dptx_bridge_detach,
	.destroy = dptx_bridge_destroy,
	.detect = dptx_bridge_detect,
	.get_modes = dptx_bridge_get_modes,
	.mode_valid = dptx_bridge_mode_valid,
	.hpd_notify = dptx_bridge_hpd_notify,
	.hpd_enable = dptx_bridge_hpd_enable,
	.dp_audio_startup = dptx_bridge_audio_startup,
	.dp_audio_prepare = dptx_bridge_audio_prepare,
	.dp_audio_shutdown = dptx_bridge_audio_shutdown,
	.dp_audio_mute_stream = dptx_bridge_audio_mute,
	.atomic_check = dptx_bridge_atomic_check,
	.atomic_enable = dptx_bridge_atomic_enable,
	.atomic_disable = dptx_bridge_atomic_disable,
	.atomic_create_state = drm_atomic_helper_bridge_create_state,
	.atomic_duplicate_state = drm_atomic_helper_bridge_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_bridge_destroy_state,
};

struct dptx_dev *dptx_bridge_alloc(struct device *dev)
{
	return devm_drm_bridge_alloc(dev, struct dptx_dev, bridge,
				     &dptx_bridge_funcs);
}
