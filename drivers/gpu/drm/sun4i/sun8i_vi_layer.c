// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Copyright (C) Jernej Skrabec <jernej.skrabec@siol.net>
 */

#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_blend.h>
#include <drm/drm_crtc.h>
#include <drm/drm_fb_dma_helper.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_atomic_helper.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_print.h>
#include <drm/drm_probe_helper.h>

#include "sun4i_crtc.h"
#include "sun60i_de35_tfbd.h"
#include "sun8i_csc.h"
#include "sun8i_mixer.h"
#include "sun8i_vi_layer.h"
#include "sun8i_vi_scaler.h"

/* DE3.5 has a single AFBC decoder in front of the VCH0 scaler. */
#define SUN60I_AFBD_CTL			0x5000
#define SUN60I_AFBD_SEQ			0x5004
#define SUN60I_AFBD_SIZE		0x5008
#define SUN60I_AFBD_BLOCKS		0x500c
#define SUN60I_AFBD_SRC_CROP		0x5010
#define SUN60I_AFBD_LAYER_CROP		0x5014
#define SUN60I_AFBD_FMT			0x5018
#define SUN60I_AFBD_HEADER_LO		0x5020
#define SUN60I_AFBD_HEADER_HI		0x5024
#define SUN60I_AFBD_OVL_SIZE		0x5030
#define SUN60I_AFBD_OVL_COORD		0x5034
#define SUN60I_AFBD_BG_COLOR		0x5038
#define SUN60I_AFBD_FILL_COLOR		0x503c
#define SUN60I_AFBD_COLOR0		0x5050
#define SUN60I_AFBD_COLOR1		0x5054

#define SUN60I_AFBC_MOD	DRM_FORMAT_MOD_ARM_AFBC(AFBC_FORMAT_MOD_BLOCK_SIZE_16x16 | \
						AFBC_FORMAT_MOD_SPARSE | AFBC_FORMAT_MOD_SPLIT)

/*
 * Local opt-in until a modifier is assigned upstream. A single 32-bit
 * lossless 16x4 image with the payload at ALIGN(width * height / 8, 4096).
 * Do not use the vendor layout with its different header alignment.
 */
#define SUN60I_TFBC_MOD 0x9254464243001004ULL
static bool tfbd;
module_param(tfbd, bool, 0444);
MODULE_PARM_DESC(tfbd, "Allow experimental DE352 VCH0 direct TFBC scanout");

bool sun60i_vi_tfbd_enabled(void)
{
	return tfbd;
}

static bool sun60i_has_afbd(const struct sun8i_layer *layer)
{
	return layer->cfg->de_type == SUN8I_MIXER_DE35 && !layer->channel;
}

static bool sun8i_vi_format_mod_supported(struct drm_plane *plane,
					  u32 format, u64 modifier)
{
	if (modifier == SUN60I_TFBC_MOD)
		return tfbd && sun60i_has_afbd(plane_to_sun8i_layer(plane)) &&
		       (format == DRM_FORMAT_ABGR8888 ||
			format == DRM_FORMAT_ABGR2101010);
	if (format == DRM_FORMAT_YUV420_10BIT || format == DRM_FORMAT_YUV420_8BIT)
		return sun60i_has_afbd(plane_to_sun8i_layer(plane)) &&
		       modifier == SUN60I_AFBC_MOD;
	return modifier == DRM_FORMAT_MOD_LINEAR;
}

static int sun60i_afbd_check(struct sun8i_layer *layer, struct drm_framebuffer *fb)
{
	struct drm_gem_dma_object *obj = drm_fb_dma_get_gem_obj(fb, 0);
	bool eight = fb->format->format == DRM_FORMAT_YUV420_8BIT;
	u64 blocks, bytes, addr;

	if (!sun60i_has_afbd(layer) || fb->modifier != SUN60I_AFBC_MOD ||
	    fb->width > 4096 || fb->height > 4096 || !obj ||
	    (!eight && fb->format->format != DRM_FORMAT_YUV420_10BIT))
		return -EINVAL;

	/* The sparse body reserves a slot per 16x16 superblock. */
	blocks = DIV_ROUND_UP(fb->width, 16) * DIV_ROUND_UP(fb->height, 16);
	bytes = ALIGN(blocks * 16, 1024) + blocks * (eight ? 384 : 512);
	addr = obj->dma_addr + fb->offsets[0];
	if (!IS_ALIGNED(addr, 1024) || addr + bytes > BIT_ULL(40) ||
	    fb->offsets[0] + bytes > obj->base.size)
		return -EINVAL;

	return 0;
}

static void sun60i_afbd_update(struct sun8i_layer *layer, struct drm_plane_state *state)
{
	struct drm_framebuffer *fb = state->fb;
	struct drm_gem_dma_object *obj = drm_fb_dma_get_gem_obj(fb, 0);
	dma_addr_t addr = obj->dma_addr + fb->offsets[0];
	struct regmap *regs = layer->regs;
	unsigned int w = drm_rect_width(&state->src) >> 16;
	unsigned int h = drm_rect_height(&state->src) >> 16;
	bool eight = fb->format->format == DRM_FORMAT_YUV420_8BIT;
	u32 max = eight ? 0xff : 0x3ff;
	u32 size = (w - 1) | ((h - 1) << 16);
	u32 crop = (state->src.x1 >> 16) | state->src.y1;

	/* The AFBC input replaces the ordinary VI overlay on this channel. */
	regmap_write(regs, SUN8I_MIXER_CHAN_VI_LAYER_ATTR(sun8i_channel_base(layer), 0), 0);
	regmap_write(regs, SUN60I_AFBD_SEQ, 0x3210);
	regmap_write(regs, SUN60I_AFBD_SIZE, size);
	regmap_write(regs, SUN60I_AFBD_BLOCKS,
		     DIV_ROUND_UP(fb->width, 16) | (DIV_ROUND_UP(fb->height, 16) << 16));
	regmap_write(regs, SUN60I_AFBD_SRC_CROP, 0);
	regmap_write(regs, SUN60I_AFBD_LAYER_CROP, crop);
	/* Layout 1, 16x16. Chroma sub-block size is 1 for YUV420, 2 for B10. */
	regmap_write(regs, SUN60I_AFBD_FMT, BIT(8) | BIT(16) |
		     (eight ? 0x2a | BIT(18) : 0x30 | BIT(19)));
	regmap_write(regs, SUN60I_AFBD_HEADER_LO, lower_32_bits(addr));
	regmap_write(regs, SUN60I_AFBD_HEADER_HI, upper_32_bits(addr));
	regmap_write(regs, SUN60I_AFBD_OVL_SIZE, size);
	regmap_write(regs, SUN60I_AFBD_OVL_COORD, 0);
	regmap_write(regs, SUN60I_AFBD_BG_COLOR, 0xff000000);
	regmap_write(regs, SUN60I_AFBD_FILL_COLOR, 0);
	regmap_write(regs, SUN60I_AFBD_COLOR0, max);
	regmap_write(regs, SUN60I_AFBD_COLOR1, max | (max << 16));
	regmap_write(regs, SUN60I_AFBD_CTL,
		     ((u32)(state->alpha >> 8) << 24) | BIT(4) | BIT(2) | BIT(0));
}

static int sun60i_tfbd_config(struct drm_plane_state *s,
			       struct sun60i_tfbd_regs *regs)
{
	struct drm_framebuffer *fb = s->fb;
	struct drm_gem_dma_object *obj = drm_fb_dma_get_gem_obj(fb, 0);
	u32 w = fb->width, h = fb->height, header, offset;

	if (!obj || !sun8i_vi_format_mod_supported(s->plane, fb->format->format,
						 fb->modifier) ||
	    !w || !h || w > 4096 || h > 4096 || fb->offsets[0] ||
	    fb->pitches[0] != w * 4 || !IS_ALIGNED(obj->dma_addr, 4096) ||
	    s->src.x1 || s->src.y1 || s->src.x2 != w << 16 ||
	    s->src.y2 != h << 16 || drm_rect_width(&s->dst) != w ||
	    drm_rect_height(&s->dst) != h || s->alpha != DRM_BLEND_ALPHA_OPAQUE ||
	    s->rotation != DRM_MODE_ROTATE_0)
		return -EINVAL;

	header = ALIGN(w * h / 8, 256);
	offset = ALIGN(header, 4096) - header;
	if (obj->base.size <= offset)
		return -EINVAL;

	return sun60i_tfbd_prepare(regs, fb->format->format, w, h, w, h,
				   obj->dma_addr + offset, obj->base.size - offset);
}

static void sun60i_vi_clear_cutout(struct sun8i_layer *layer)
{
	u32 base = sun8i_channel_base(layer);
	unsigned int i;

	if (!layer->clipped)
		return;
	for (i = 1; i < 4; i++)
		regmap_write(layer->regs, SUN8I_MIXER_CHAN_VI_LAYER_ATTR(base, i), 0);
	regmap_write(layer->regs, SUN8I_MIXER_CHAN_VI_LAYER_COORD(base, 0), 0);
	layer->clipped = false;
}

static void sun8i_vi_layer_atomic_disable(struct drm_plane *plane,
					  struct drm_atomic_commit *state)
{
	struct sun8i_layer *layer = plane_to_sun8i_layer(plane);
	u32 ch_base = sun8i_channel_base(layer);

	sun60i_vi_clear_cutout(layer);
	if (tfbd && sun60i_has_afbd(layer))
		regmap_write(layer->regs, SUN60I_TFBD_BASE, 0);
	if (sun60i_has_afbd(layer))
		regmap_write(layer->regs, SUN60I_AFBD_CTL, 0);
	regmap_write(layer->regs,
		     SUN8I_MIXER_CHAN_VI_LAYER_ATTR(ch_base, layer->overlay), 0);
}

static void sun8i_vi_layer_update_attributes(struct sun8i_layer *layer,
					     struct drm_plane *plane)
{
	struct drm_plane_state *state = plane->state;
	const struct drm_format_info *fmt;
	u32 val, ch_base, hw_fmt;

	ch_base = sun8i_channel_base(layer);
	fmt = state->fb->format;
	sun8i_mixer_drm_format_to_hw(fmt->format, &hw_fmt);

	val = hw_fmt << SUN8I_MIXER_CHAN_VI_LAYER_ATTR_FBFMT_OFFSET;
	if (!fmt->is_yuv)
		val |= SUN8I_MIXER_CHAN_VI_LAYER_ATTR_RGB_MODE;
	val |= SUN8I_MIXER_CHAN_VI_LAYER_ATTR_EN;
	if (sun8i_layer_is_premultiplied(layer, state))
		val |= SUN60I_DE35_LAYER_ATTR_PREMULTIPLIED;
	if (layer->cfg->de_type >= SUN8I_MIXER_DE3) {
		val |= SUN50I_MIXER_CHAN_VI_LAYER_ATTR_ALPHA(state->alpha >> 8);
		val |= (state->alpha == DRM_BLEND_ALPHA_OPAQUE) ?
			SUN50I_MIXER_CHAN_VI_LAYER_ATTR_ALPHA_MODE_PIXEL :
			SUN50I_MIXER_CHAN_VI_LAYER_ATTR_ALPHA_MODE_COMBINED;
	}

	regmap_write(layer->regs,
		     SUN8I_MIXER_CHAN_VI_LAYER_ATTR(ch_base, layer->overlay), val);

	if (layer->cfg->de2_fcc_alpha) {
		regmap_write(layer->regs,
			     SUN8I_MIXER_FCC_GLOBAL_ALPHA_REG,
			     SUN8I_MIXER_FCC_GLOBAL_ALPHA(state->alpha >> 8));
	}
}

static void sun8i_vi_layer_update_coord(struct sun8i_layer *layer,
					struct drm_plane *plane)
{
	struct drm_plane_state *state = plane->state;
	struct sun4i_crtc *scrtc = drm_crtc_to_sun4i_crtc(state->crtc);
	struct sun8i_mixer *mixer = engine_to_sun8i_mixer(scrtc->engine);
	const struct drm_format_info *format = state->fb->format;
	u32 src_w, src_h, dst_w, dst_h;
	u32 outsize, insize;
	u32 hphase, vphase;
	u32 hn = 0, hm = 0;
	u32 vn = 0, vm = 0;
	bool subsampled;
	u32 ch_base;

	DRM_DEBUG_DRIVER("Updating VI channel %d overlay %d\n",
			 layer->channel, layer->overlay);

	ch_base = sun8i_channel_base(layer);

	src_w = drm_rect_width(&state->src) >> 16;
	src_h = drm_rect_height(&state->src) >> 16;
	dst_w = drm_rect_width(&state->dst);
	dst_h = drm_rect_height(&state->dst);

	hphase = state->src.x1 & 0xffff;
	vphase = state->src.y1 & 0xffff;

	/* make coordinates dividable by subsampling factor */
	if (format->hsub > 1) {
		int mask, remainder;

		mask = format->hsub - 1;
		remainder = (state->src.x1 >> 16) & mask;
		src_w = (src_w + remainder) & ~mask;
		hphase += remainder << 16;
	}

	if (format->vsub > 1) {
		int mask, remainder;

		mask = format->vsub - 1;
		remainder = (state->src.y1 >> 16) & mask;
		src_h = (src_h + remainder) & ~mask;
		vphase += remainder << 16;
	}

	insize = SUN8I_MIXER_SIZE(src_w, src_h);
	outsize = SUN8I_MIXER_SIZE(dst_w, dst_h);

	/* Set height and width */
	DRM_DEBUG_DRIVER("Layer source offset X: %d Y: %d\n",
			 (state->src.x1 >> 16) & ~(format->hsub - 1),
			 (state->src.y1 >> 16) & ~(format->vsub - 1));
	DRM_DEBUG_DRIVER("Layer source size W: %d H: %d\n", src_w, src_h);
	regmap_write(layer->regs,
		     SUN8I_MIXER_CHAN_VI_LAYER_SIZE(ch_base, layer->overlay),
		     insize);
	regmap_write(layer->regs,
		     SUN8I_MIXER_CHAN_VI_OVL_SIZE(ch_base),
		     insize);

	/*
	 * Scaler must be enabled for subsampled formats, so it scales
	 * chroma to same size as luma.
	 */
	subsampled = format->hsub > 1 || format->vsub > 1;

	if (insize != outsize || subsampled || hphase || vphase) {
		unsigned int scanline, required;
		struct drm_display_mode *mode;
		u32 hscale, vscale, fps;
		u64 ability;

		DRM_DEBUG_DRIVER("HW scaling is enabled\n");

		mode = &plane->state->crtc->state->mode;
		if (layer->cfg->de_type == SUN8I_MIXER_DE35) {
			/*
			 * Allow 90% of the DE clock for fetching source
			 * pixels during the destination's active lines.
			 * The line store was checked at atomic_check time.
			 */
			ability = (u64)(clk_get_rate(mixer->mod_clk) / 1000) *
				  mode->htotal * dst_h * 9;
			ability = div64_u64(ability, (u64)src_w * mode->clock * 10);
			/*
			 * AFBD feeds the scaler directly. The vertical coarse
			 * decimator belongs to the bypassed VI overlay, so the
			 * scaler must consume the entire AFBC source rectangle.
			 */
			if (ability < src_h &&
			    state->fb->modifier != SUN60I_AFBC_MOD) {
				vm = src_h;
				vn = max_t(u32, 8, round_down(ability, format->vsub));
				src_h = vn;
			}
		} else {
			fps = (mode->clock * 1000) / (mode->vtotal * mode->htotal);
			ability = clk_get_rate(mixer->mod_clk);
			/* BSP algorithm assumes 80% efficiency of VI scaler unit */
			ability *= 80;
			do_div(ability, mode->vdisplay * fps * max(src_w, dst_w));

			required = src_h * 100 / dst_h;

			if (ability < required) {
				DRM_DEBUG_DRIVER("Using vertical coarse scaling\n");
				vm = src_h;
				vn = (u32)ability * dst_h / 100;
				src_h = vn;
			}

			/* it seems that every RGB scaler has buffer for 2048 pixels */
			scanline = subsampled ? layer->cfg->scanline_yuv : 2048;

			if (src_w > scanline) {
				DRM_DEBUG_DRIVER("Using horizontal coarse scaling\n");
				hm = src_w;
				hn = scanline;
				src_w = hn;
			}
		}

		hscale = (src_w << 16) / dst_w;
		vscale = (src_h << 16) / dst_h;

		sun8i_vi_scaler_setup(layer, src_w, src_h, dst_w, dst_h,
				      hscale, vscale, hphase, vphase, format);
		sun8i_vi_scaler_enable(layer, true);
	} else {
		DRM_DEBUG_DRIVER("HW scaling is not needed\n");
		sun8i_vi_scaler_enable(layer, false);
	}

	regmap_write(layer->regs,
		     SUN8I_MIXER_CHAN_VI_HDS_Y(ch_base),
		     SUN8I_MIXER_CHAN_VI_DS_N(hn) |
		     SUN8I_MIXER_CHAN_VI_DS_M(hm));
	regmap_write(layer->regs,
		     SUN8I_MIXER_CHAN_VI_HDS_UV(ch_base),
		     SUN8I_MIXER_CHAN_VI_DS_N(hn) |
		     SUN8I_MIXER_CHAN_VI_DS_M(hm));
	regmap_write(layer->regs,
		     SUN8I_MIXER_CHAN_VI_VDS_Y(ch_base),
		     SUN8I_MIXER_CHAN_VI_DS_N(vn) |
		     SUN8I_MIXER_CHAN_VI_DS_M(vm));
	regmap_write(layer->regs,
		     SUN8I_MIXER_CHAN_VI_VDS_UV(ch_base),
		     SUN8I_MIXER_CHAN_VI_DS_N(vn) |
		     SUN8I_MIXER_CHAN_VI_DS_M(vm));
}

static void sun8i_vi_layer_update_buffer(struct sun8i_layer *layer,
					 struct drm_plane_state *state)
{
	struct drm_framebuffer *fb = state->fb;
	const struct drm_format_info *format = fb->format;
	dma_addr_t dma_addr;
	u32 ch_base;
	int i;

	ch_base = sun8i_channel_base(layer);

	for (i = 0; i < format->num_planes; i++) {
		/* Get the start of the displayed memory */
		dma_addr = drm_fb_dma_get_gem_addr(fb, state, i);

		/* Set the line width */
		DRM_DEBUG_DRIVER("Layer %d. line width: %d bytes\n",
				 i + 1, fb->pitches[i]);
		regmap_write(layer->regs,
			     SUN8I_MIXER_CHAN_VI_LAYER_PITCH(ch_base,
							     layer->overlay, i),
			     fb->pitches[i]);

		DRM_DEBUG_DRIVER("Setting %d. buffer address to %pad\n",
				 i + 1, &dma_addr);

		regmap_write(layer->regs,
			     SUN8I_MIXER_CHAN_VI_LAYER_TOP_LADDR(ch_base,
								 layer->overlay, i),
			     lower_32_bits(dma_addr));
		if (layer->cfg->de_type == SUN8I_MIXER_DE35)
			regmap_update_bits(layer->regs,
					   SUN8I_MIXER_CHAN_VI_TOP_HADDR(ch_base, i),
					   0xff << (8 * layer->overlay),
					   (upper_32_bits(dma_addr) & 0xff) <<
					   (8 * layer->overlay));
	}
}

/* The four VI slots share a scaler and a blender input. Keep the
 * channel size unchanged and fetch only the visible desktop strips.
 * Do this in the mixer commit: a video-only flip can move the hole
 * without updating the RGB plane. All changes land in the same RCQ.
 */
void sun60i_vi_clip_desktop(struct drm_plane_state *s, const struct drm_rect *video)
{
	struct sun8i_layer *layer = plane_to_sun8i_layer(s->plane);
	struct drm_framebuffer *fb = s->fb;
	struct drm_rect r, part[4];
	u32 base = sun8i_channel_base(layer);
	u32 pitch = fb->pitches[0], attr, high = 0;
	int w = drm_rect_width(&s->dst), h = drm_rect_height(&s->dst);
	unsigned int i, slot = 0;
	dma_addr_t start;

	if (!video || layer->overlay || fb->modifier != DRM_FORMAT_MOD_LINEAR ||
	    fb->format->is_yuv || fb->format->cpp[0] != 4 ||
	    s->rotation != DRM_MODE_ROTATE_0 ||
	    (s->src.x1 | s->src.y1) & 0xffff ||
	    drm_rect_width(&s->src) != w << 16 ||
	    drm_rect_height(&s->src) != h << 16)
		goto restore;

	r = *video;
	if (!drm_rect_intersect(&r, &s->dst))
		goto restore;
	drm_rect_translate(&r, -s->dst.x1, -s->dst.y1);
	/* Keep the same burst alignment for the right-hand strip. */
	r.x1 = ALIGN(r.x1, 16);
	r.x2 = round_down(r.x2, 16);
	if (!drm_rect_visible(&r) ||
	    (!r.x1 && !r.y1 && r.x2 == w && r.y2 == h))
		goto restore;

	if (layer->clipped && drm_rect_equals(&r, &layer->cutout))
		return;

	part[0] = (struct drm_rect) { 0, 0, w, r.y1 };
	part[1] = (struct drm_rect) { 0, r.y1, r.x1, r.y2 };
	part[2] = (struct drm_rect) { r.x2, r.y1, w, r.y2 };
	part[3] = (struct drm_rect) { 0, r.y2, w, h };
	start = drm_fb_dma_get_gem_addr(fb, s, 0);
	if (regmap_read(layer->regs, SUN8I_MIXER_CHAN_VI_LAYER_ATTR(base, 0), &attr))
		goto restore;
	for (i = 0; i < ARRAY_SIZE(part); i++) {
		const struct drm_rect *p = &part[i];
		dma_addr_t addr;

		if (!drm_rect_visible(p))
			continue;
		addr = start + (dma_addr_t)p->y1 * pitch + p->x1 * 4;
		regmap_write(layer->regs, SUN8I_MIXER_CHAN_VI_LAYER_COORD(base, slot),
			     SUN8I_MIXER_COORD(p->x1, p->y1));
		regmap_write(layer->regs, SUN8I_MIXER_CHAN_VI_LAYER_SIZE(base, slot),
			     SUN8I_MIXER_SIZE(drm_rect_width(p), drm_rect_height(p)));
		regmap_write(layer->regs, SUN8I_MIXER_CHAN_VI_LAYER_PITCH(base, slot, 0),
			     pitch);
		regmap_write(layer->regs, SUN8I_MIXER_CHAN_VI_LAYER_TOP_LADDR(base, slot, 0),
			     lower_32_bits(addr));
		high |= (upper_32_bits(addr) & 0xff) << (8 * slot);
		regmap_write(layer->regs, SUN8I_MIXER_CHAN_VI_LAYER_ATTR(base, slot), attr);
		slot++;
	}
	regmap_write(layer->regs, SUN8I_MIXER_CHAN_VI_TOP_HADDR(base, 0), high);
	for (; slot < ARRAY_SIZE(part); slot++)
		regmap_write(layer->regs, SUN8I_MIXER_CHAN_VI_LAYER_ATTR(base, slot), 0);
	layer->cutout = r;
	layer->clipped = true;
	return;

restore:
	if (!layer->clipped)
		return;
	sun60i_vi_clear_cutout(layer);
	regmap_write(layer->regs, SUN8I_MIXER_CHAN_VI_LAYER_SIZE(base, 0),
		     SUN8I_MIXER_SIZE(w, h));
	sun8i_vi_layer_update_buffer(layer, s);
}

static int sun8i_vi_layer_atomic_check(struct drm_plane *plane,
				       struct drm_atomic_commit *state)
{
	struct drm_plane_state *new_plane_state = drm_atomic_get_new_plane_state(state,
										 plane);
	struct sun8i_layer *layer = plane_to_sun8i_layer(plane);
	struct drm_crtc *crtc = new_plane_state->crtc;
	struct drm_crtc_state *crtc_state;
	const struct drm_format_info *fmt;
	int min_scale, max_scale, ret;
	u32 hw_fmt;

	if (!crtc)
		return 0;

	crtc_state = drm_atomic_get_new_crtc_state(state, crtc);
	if (WARN_ON(!crtc_state))
		return -EINVAL;

	fmt = new_plane_state->fb->format;
	if (new_plane_state->fb->modifier == SUN60I_AFBC_MOD)
		ret = sun60i_afbd_check(layer, new_plane_state->fb);
	else
		ret = sun8i_mixer_drm_format_to_hw(fmt->format, &hw_fmt);
	if (ret) {
		DRM_DEBUG_DRIVER("Invalid plane format\n");
		return ret;
	}

	min_scale = DRM_PLANE_NO_SCALING;
	max_scale = DRM_PLANE_NO_SCALING;

	if (layer->cfg->scaler_mask & BIT(layer->channel)) {
		min_scale = SUN8I_VI_SCALER_SCALE_MIN;
		max_scale = SUN8I_VI_SCALER_SCALE_MAX;
	}

	ret = drm_atomic_helper_check_plane_state(new_plane_state,
						  crtc_state,
						  min_scale, max_scale,
						  true, true);
	if (ret)
		return ret;

	if (new_plane_state->visible && layer->cfg->de_type == SUN8I_MIXER_DE35) {
		if (!crtc_state->mode.clock)
			return -EINVAL;

		if (new_plane_state->fb->modifier == SUN60I_TFBC_MOD) {
			struct sun60i_tfbd_regs regs;

			return sun60i_tfbd_config(new_plane_state, &regs);
		}
		return sun60i_de35_scaler_check(layer, new_plane_state);
	}

	/*
	 * Fractional source coordinates can only be handled by the scaler,
	 * so reject them on channels without one.
	 */
	if (new_plane_state->visible &&
	    !(layer->cfg->scaler_mask & BIT(layer->channel)) &&
	    ((new_plane_state->src.x1 | new_plane_state->src.y1 |
	      new_plane_state->src.x2 | new_plane_state->src.y2) & 0xffff)) {
		DRM_DEBUG_DRIVER("Fractional source coordinates need scaler\n");
		return -EINVAL;
	}

	return 0;
}

static void sun8i_vi_layer_atomic_update(struct drm_plane *plane,
					 struct drm_atomic_commit *state)
{
	struct drm_plane_state *new_state = drm_atomic_get_new_plane_state(state,
									   plane);
	struct sun8i_layer *layer = plane_to_sun8i_layer(plane);

	if (!new_state->crtc || !new_state->visible) {
		sun8i_vi_layer_atomic_disable(plane, state);
		return;
	}

	sun60i_vi_clear_cutout(layer);
	if (new_state->fb->modifier == SUN60I_TFBC_MOD) {
		struct sun60i_tfbd_regs regs;
		u32 base = sun8i_channel_base(layer);

		if (WARN_ON_ONCE(sun60i_tfbd_config(new_state, &regs)))
			return;
		sun8i_vi_layer_update_coord(layer, plane);
		sun8i_csc_config(layer, new_state);
		regmap_write(layer->regs, SUN60I_AFBD_CTL, 0);
		regmap_write(layer->regs, SUN8I_MIXER_CHAN_VI_LAYER_ATTR(base, 0), 0);
		regmap_bulk_write(layer->regs, SUN60I_TFBD_BASE, &regs,
				  sizeof(regs) / sizeof(u32));
		return;
	}
	if (tfbd && sun60i_has_afbd(layer))
		regmap_write(layer->regs, SUN60I_TFBD_BASE, 0);
	if (new_state->fb->modifier == SUN60I_AFBC_MOD) {
		sun8i_vi_layer_update_coord(layer, plane);
		sun8i_csc_config(layer, new_state);
		sun60i_afbd_update(layer, new_state);
		return;
	}

	if (sun60i_has_afbd(layer))
		regmap_write(layer->regs, SUN60I_AFBD_CTL, 0);
	sun8i_vi_layer_update_attributes(layer, plane);
	sun8i_vi_layer_update_coord(layer, plane);
	sun8i_csc_config(layer, new_state);
	sun8i_vi_layer_update_buffer(layer, new_state);
}

static const struct drm_plane_helper_funcs sun8i_vi_layer_helper_funcs = {
	.atomic_check	= sun8i_vi_layer_atomic_check,
	.atomic_update	= sun8i_vi_layer_atomic_update,
	.atomic_disable	= sun8i_vi_layer_atomic_disable,
};

static const struct drm_plane_funcs sun8i_vi_layer_funcs = {
	.format_mod_supported	= sun8i_vi_format_mod_supported,
	.atomic_destroy_state	= drm_atomic_helper_plane_destroy_state,
	.atomic_duplicate_state	= drm_atomic_helper_plane_duplicate_state,
	.destroy		= drm_plane_cleanup,
	.disable_plane		= drm_atomic_helper_disable_plane,
	.reset			= drm_atomic_helper_plane_reset,
	.update_plane		= drm_atomic_helper_update_plane,
};

/*
 * While DE2 VI layer supports same RGB formats as UI layer, alpha
 * channel is ignored. This structure lists all unique variants
 * where alpha channel is replaced with "don't care" (X) channel.
 */
static const u32 sun8i_vi_layer_formats[] = {
	DRM_FORMAT_BGR565,
	DRM_FORMAT_BGR888,
	DRM_FORMAT_BGRX4444,
	DRM_FORMAT_BGRX5551,
	DRM_FORMAT_BGRX8888,
	DRM_FORMAT_RGB565,
	DRM_FORMAT_RGB888,
	DRM_FORMAT_RGBX4444,
	DRM_FORMAT_RGBX5551,
	DRM_FORMAT_RGBX8888,
	DRM_FORMAT_XBGR1555,
	DRM_FORMAT_XBGR4444,
	DRM_FORMAT_XBGR8888,
	DRM_FORMAT_XRGB1555,
	DRM_FORMAT_XRGB4444,
	DRM_FORMAT_XRGB8888,

	DRM_FORMAT_NV16,
	DRM_FORMAT_NV12,
	DRM_FORMAT_NV21,
	DRM_FORMAT_NV61,
	DRM_FORMAT_UYVY,
	DRM_FORMAT_VYUY,
	DRM_FORMAT_YUYV,
	DRM_FORMAT_YVYU,
	DRM_FORMAT_YUV411,
	DRM_FORMAT_YUV420,
	DRM_FORMAT_YUV422,
	DRM_FORMAT_YVU411,
	DRM_FORMAT_YVU420,
	DRM_FORMAT_YVU422,
};

static const u32 sun8i_vi_layer_de3_formats[] = {
	DRM_FORMAT_ABGR1555,
	DRM_FORMAT_ABGR2101010,
	DRM_FORMAT_ABGR4444,
	DRM_FORMAT_ABGR8888,
	DRM_FORMAT_ARGB1555,
	DRM_FORMAT_ARGB2101010,
	DRM_FORMAT_ARGB4444,
	DRM_FORMAT_ARGB8888,
	DRM_FORMAT_BGR565,
	DRM_FORMAT_BGR888,
	DRM_FORMAT_BGRA1010102,
	DRM_FORMAT_BGRA5551,
	DRM_FORMAT_BGRA4444,
	DRM_FORMAT_BGRA8888,
	DRM_FORMAT_BGRX8888,
	DRM_FORMAT_RGB565,
	DRM_FORMAT_RGB888,
	DRM_FORMAT_RGBA1010102,
	DRM_FORMAT_RGBA4444,
	DRM_FORMAT_RGBA5551,
	DRM_FORMAT_RGBA8888,
	DRM_FORMAT_RGBX8888,
	DRM_FORMAT_XBGR8888,
	DRM_FORMAT_XRGB8888,

	DRM_FORMAT_NV16,
	DRM_FORMAT_NV12,
	DRM_FORMAT_NV21,
	DRM_FORMAT_NV61,
	DRM_FORMAT_P010,
	DRM_FORMAT_P210,
	DRM_FORMAT_UYVY,
	DRM_FORMAT_VYUY,
	DRM_FORMAT_YUYV,
	DRM_FORMAT_YVYU,
	DRM_FORMAT_YUV411,
	DRM_FORMAT_YUV420,
	DRM_FORMAT_YUV422,
	DRM_FORMAT_YVU411,
	DRM_FORMAT_YVU420,
	DRM_FORMAT_YVU422,
};

static const u32 sun8i_vi_layer_de3_no_yuv_formats[] = {
	DRM_FORMAT_ABGR1555,
	DRM_FORMAT_ABGR2101010,
	DRM_FORMAT_ABGR4444,
	DRM_FORMAT_ABGR8888,
	DRM_FORMAT_ARGB1555,
	DRM_FORMAT_ARGB2101010,
	DRM_FORMAT_ARGB4444,
	DRM_FORMAT_ARGB8888,
	DRM_FORMAT_BGR565,
	DRM_FORMAT_BGR888,
	DRM_FORMAT_BGRA1010102,
	DRM_FORMAT_BGRA5551,
	DRM_FORMAT_BGRA4444,
	DRM_FORMAT_BGRA8888,
	DRM_FORMAT_BGRX8888,
	DRM_FORMAT_RGB565,
	DRM_FORMAT_RGB888,
	DRM_FORMAT_RGBA1010102,
	DRM_FORMAT_RGBA4444,
	DRM_FORMAT_RGBA5551,
	DRM_FORMAT_RGBA8888,
	DRM_FORMAT_RGBX8888,
	DRM_FORMAT_XBGR8888,
	DRM_FORMAT_XRGB8888,
};

static const u32 sun60i_vi_layer_de35_formats[] = {
	DRM_FORMAT_ABGR1555,
	DRM_FORMAT_ABGR2101010,
	DRM_FORMAT_ABGR4444,
	DRM_FORMAT_ABGR8888,
	DRM_FORMAT_ARGB1555,
	DRM_FORMAT_ARGB2101010,
	DRM_FORMAT_ARGB4444,
	DRM_FORMAT_ARGB8888,
	DRM_FORMAT_BGR565,
	DRM_FORMAT_BGR888,
	DRM_FORMAT_BGRA1010102,
	DRM_FORMAT_BGRA5551,
	DRM_FORMAT_BGRA4444,
	DRM_FORMAT_BGRA8888,
	DRM_FORMAT_BGRX8888,
	DRM_FORMAT_RGB565,
	DRM_FORMAT_RGB888,
	DRM_FORMAT_RGBA1010102,
	DRM_FORMAT_RGBA4444,
	DRM_FORMAT_RGBA5551,
	DRM_FORMAT_RGBA8888,
	DRM_FORMAT_RGBX8888,
	DRM_FORMAT_XBGR8888,
	DRM_FORMAT_XRGB8888,

	DRM_FORMAT_NV12,
	DRM_FORMAT_P010,
	/* AFBC-only formats must be last, only VCH0 can fetch them. */
	DRM_FORMAT_YUV420_8BIT,
	DRM_FORMAT_YUV420_10BIT,
};

static const uint64_t sun60i_vch0_modifiers[] = {
	SUN60I_TFBC_MOD,
	DRM_FORMAT_MOD_LINEAR,
	SUN60I_AFBC_MOD,
	DRM_FORMAT_MOD_INVALID,
};

static const uint64_t sun8i_layer_modifiers[] = {
	DRM_FORMAT_MOD_LINEAR,
	DRM_FORMAT_MOD_INVALID
};

struct sun8i_layer *sun8i_vi_layer_init_one(struct drm_device *drm,
					    enum drm_plane_type type,
					    struct regmap *regs,
					    int index, int phy_index,
					    int plane_cnt,
					    const struct sun8i_layer_cfg *cfg)
{
	u32 supported_encodings, supported_ranges;
	unsigned int format_count;
	struct sun8i_layer *layer;
	bool yuv_support = true;
	const u32 *formats;
	const u64 *modifiers = sun8i_layer_modifiers;
	int ret;

	layer = devm_kzalloc(drm->dev, sizeof(*layer), GFP_KERNEL);
	if (!layer)
		return ERR_PTR(-ENOMEM);

	layer->type = SUN8I_LAYER_TYPE_VI;
	layer->index = index;
	layer->channel = phy_index;
	layer->overlay = 0;
	layer->regs = regs;
	layer->cfg = cfg;

	if (layer->cfg->de_type >= SUN8I_MIXER_DE3) {
		/*
		 * TODO: DE33 drivers doesn't support scaling yet, which is a
		 * requirement for YUV support.
		 */
		yuv_support = layer->cfg->scaler_mask & BIT(phy_index);
		if (layer->cfg->de_type == SUN8I_MIXER_DE35) {
			formats = sun60i_vi_layer_de35_formats;
			format_count = ARRAY_SIZE(sun60i_vi_layer_de35_formats);
			if (sun60i_has_afbd(layer))
				modifiers = &sun60i_vch0_modifiers[!tfbd];
			else
				format_count -= 2;
		} else if (yuv_support) {
			formats = sun8i_vi_layer_de3_formats;
			format_count = ARRAY_SIZE(sun8i_vi_layer_de3_formats);
		} else {
			formats = sun8i_vi_layer_de3_no_yuv_formats;
			format_count = ARRAY_SIZE(sun8i_vi_layer_de3_no_yuv_formats);
		}
	} else {
		formats = sun8i_vi_layer_formats;
		format_count = ARRAY_SIZE(sun8i_vi_layer_formats);
	}

	/* possible crtcs are set later */
	ret = drm_universal_plane_init(drm, &layer->plane, 0,
				       &sun8i_vi_layer_funcs,
				       formats, format_count,
				       modifiers,
				       type, NULL);
	if (ret) {
		dev_err(drm->dev, "Couldn't initialize layer\n");
		return ERR_PTR(ret);
	}

	if (layer->cfg->de2_fcc_alpha || layer->cfg->de_type >= SUN8I_MIXER_DE3) {
		ret = drm_plane_create_alpha_property(&layer->plane);
		if (ret) {
			dev_err(drm->dev, "Couldn't add alpha property\n");
			return ERR_PTR(ret);
		}
	}

	ret = drm_plane_create_zpos_property(&layer->plane, index,
					     0, plane_cnt - 1);
	if (ret) {
		dev_err(drm->dev, "Couldn't add zpos property\n");
		return ERR_PTR(ret);
	}

	if (yuv_support) {
		supported_encodings = BIT(DRM_COLOR_YCBCR_BT601) |
				      BIT(DRM_COLOR_YCBCR_BT709);
		if (layer->cfg->de_type >= SUN8I_MIXER_DE3)
			supported_encodings |= BIT(DRM_COLOR_YCBCR_BT2020);

		supported_ranges = BIT(DRM_COLOR_YCBCR_LIMITED_RANGE) |
				   BIT(DRM_COLOR_YCBCR_FULL_RANGE);

		ret = drm_plane_create_color_properties(&layer->plane,
							supported_encodings,
							supported_ranges,
							DRM_COLOR_YCBCR_BT709,
							DRM_COLOR_YCBCR_LIMITED_RANGE);
		if (ret) {
			dev_err(drm->dev, "Couldn't add encoding and range properties!\n");
			return ERR_PTR(ret);
		}
	}

	drm_plane_helper_add(&layer->plane, &sun8i_vi_layer_helper_funcs);

	return layer;
}
