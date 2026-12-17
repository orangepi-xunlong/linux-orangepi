// SPDX-License-Identifier: GPL-2.0-only
/* HEVC Main encoding on the Allwinner E213. */
#include <linux/iopoll.h>
#include <linux/sizes.h>
#include <media/v4l2-nal-hevc.h>
#include <media/v4l2-nal-rbsp.h>

#include "sun60i-ve2.h"

#define VE2_HEVC_MODE			GENMASK(17, 16)
#define VE2_HEVC_PUT_HEADER		BIT(31)
#define VE2_HEVC_POC_BITS		8

enum ve2_hevc_workspace {
	VE2_HEVC_SUBPIX0,
	VE2_HEVC_SUBPIX1,
	VE2_HEVC_MB,
	VE2_HEVC_LINE,
	VE2_HEVC_MV0,
	VE2_HEVC_MV1,
	VE2_HEVC_SAO,
	VE2_HEVC_ISP,
	VE2_HEVC_DEBLOCK,
	VE2_HEVC_MV_TMP,
	VE2_HEVC_NUM_WORK_BUFS,
};

static void ve2_hevc_profile(struct ve2_ctx *ctx, struct nal_hevc_profile_tier_level *ptl)
{
	ptl->general_profile_idc = nal_hevc_profile(V4L2_MPEG_VIDEO_HEVC_PROFILE_MAIN);
	ptl->general_profile_compatibility_flag[1] = 1;
	ptl->general_progressive_source_flag = 1;
	ptl->general_non_packed_constraint_flag = 1;
	ptl->general_frame_only_constraint_flag = 1;
	ptl->general_level_idc = nal_hevc_level(ctx->hevc_level->cur.val);
}

static int ve2_hevc_parameter_sets(struct ve2_ctx *ctx)
{
	struct ve2_inter *state = &ctx->inter;
	struct device *dev = ctx->dev->dev;
	struct nal_hevc_vps *vps;
	struct nal_hevc_sps *sps;
	struct nal_hevc_pps pps = {
		.cabac_init_present_flag = 1,
		.cu_qp_delta_enabled_flag = 1,
		.diff_cu_qp_delta_depth = 1,
		.pps_cb_qp_offset = -4,
		.pps_cr_qp_offset = -4,
		.pps_loop_filter_across_slices_enabled_flag = 1,
		.deblocking_filter_control_present_flag = 1,
	};
	u8 *data = state->parameter_sets;
	size_t capacity = sizeof(state->parameter_sets);
	ssize_t bytes;
	size_t len;

	vps = kvzalloc_obj(*vps);
	if (!vps)
		return -ENOMEM;
	vps->base_layer_internal_flag = 1;
	vps->base_layer_available_flag = 1;
	vps->temporal_id_nesting_flag = 1;
	vps->max_dec_pic_buffering_minus1[0] = 1;
	ve2_hevc_profile(ctx, &vps->profile_tier_level);
	bytes = nal_hevc_write_vps(dev, data, capacity, vps);
	kvfree(vps);
	if (bytes < 0)
		return bytes;
	len = bytes;

	sps = kzalloc_obj(*sps);
	if (!sps)
		return -ENOMEM;
	ve2_hevc_profile(ctx, &sps->profile_tier_level);
	sps->temporal_id_nesting_flag = 1;
	sps->chroma_format_idc = 1;
	sps->pic_width_in_luma_samples = ALIGN(ctx->raw.width, 8);
	sps->pic_height_in_luma_samples = ALIGN(ctx->raw.height, 8);
	sps->conf_win_bottom_offset =
		(sps->pic_height_in_luma_samples - ctx->raw.height) / 2;
	sps->conformance_window_flag = !!sps->conf_win_bottom_offset;
	sps->log2_max_pic_order_cnt_lsb_minus4 = VE2_HEVC_POC_BITS - 4;
	sps->max_dec_pic_buffering_minus1[0] = 1;
	sps->log2_diff_max_min_luma_coding_block_size = 2;
	sps->log2_diff_max_min_luma_transform_block_size = 3;
	sps->max_transform_hierarchy_depth_inter = 1;
	sps->max_transform_hierarchy_depth_intra = 1;
	sps->sample_adaptive_offset_enabled_flag = 1;
	/* Use spatial merge candidates only. */
	sps->strong_intra_smoothing_enabled_flag = 1;
	sps->vui_parameters_present_flag = 1;
	sps->vui.video_signal_type_present_flag = 1;
	sps->vui.video_format = 5; /* Unspecified */
	sps->vui.video_full_range_flag = nal_hevc_full_range(ctx->raw.quantization);
	sps->vui.colour_description_present_flag = 1;
	sps->vui.colour_primaries = nal_hevc_color_primaries(ctx->raw.colorspace);
	sps->vui.transfer_characteristics =
		nal_hevc_transfer_characteristics(ctx->raw.colorspace, ctx->raw.xfer_func);
	sps->vui.matrix_coeffs =
		nal_hevc_matrix_coeffs(ctx->raw.colorspace, ctx->raw.ycbcr_enc);

	/* H.273 assigns sRGB the BT.709 primaries and IEC 61966-2-1 curve. */
	if (ctx->raw.colorspace == V4L2_COLORSPACE_SRGB ||
	    ctx->raw.colorspace == V4L2_COLORSPACE_JPEG) {
		sps->vui.colour_primaries = 1;
		if (ctx->raw.xfer_func == V4L2_XFER_FUNC_DEFAULT ||
		    ctx->raw.xfer_func == V4L2_XFER_FUNC_SRGB)
			sps->vui.transfer_characteristics = 13;
	}
	sps->vui.vui_timing_info_present_flag = 1;
	sps->vui.vui_num_units_in_tick = ctx->timeperframe.numerator;
	sps->vui.vui_time_scale = ctx->timeperframe.denominator;
	bytes = nal_hevc_write_sps(dev, data + len, capacity - len, sps);
	kfree(sps);
	if (bytes < 0)
		return bytes;
	len += bytes;

	bytes = nal_hevc_write_pps(dev, data + len, capacity - len, &pps);
	if (bytes < 0)
		return bytes;
	state->parameter_size = len + bytes;
	return 0;
}

int ve2_hevc_start(struct ve2_ctx *ctx)
{
	int ret = ve2_hevc_parameter_sets(ctx);

	if (ret)
		return ret;
	return ve2_inter_alloc(ctx, VE2_HEVC_NUM_WORK_BUFS);
}

static int ve2_hevc_slice_header(u8 data[64], bool idr, unsigned int poc, unsigned int qp)
{
	struct rbsp rbsp;
	unsigned int ue;
	int se;
	int bit;

	data[0] = data[1] = data[2] = 0;
	data[3] = 1;
	data[4] = (idr ? 19 : 1) << 1;
	data[5] = 1;
	rbsp_init(&rbsp, data + 6, 58, &nal_rbsp_write_ops);
	bit = 1;
	rbsp_bit(&rbsp, &bit); /* first_slice_segment_in_pic_flag */
	bit = 0;
	if (idr)
		rbsp_bit(&rbsp, &bit); /* no_output_of_prior_pics_flag */
	ue = 0;
	rbsp_uev(&rbsp, &ue); /* slice_pic_parameter_set_id */
	ue = idr ? 2 : 1;
	rbsp_uev(&rbsp, &ue);
	if (!idr) {
		int cnt = poc;

		rbsp_bits(&rbsp, VE2_HEVC_POC_BITS, &cnt);
		rbsp_bit(&rbsp, &bit); /* Short-term RPS is carried in this slice. */
		ue = 1;
		rbsp_uev(&rbsp, &ue); /* num_negative_pics */
		ue = 0;
		rbsp_uev(&rbsp, &ue); /* num_positive_pics */
		rbsp_uev(&rbsp, &ue); /* delta_poc_s0_minus1 */
		bit = 1;
		rbsp_bit(&rbsp, &bit); /* used_by_curr_pic_s0 */
	}
	bit = 1;
	rbsp_bit(&rbsp, &bit); /* slice_sao_luma_flag */
	rbsp_bit(&rbsp, &bit); /* slice_sao_chroma_flag */
	if (!idr) {
		bit = 0;
		rbsp_bit(&rbsp, &bit); /* num_ref_idx_active_override_flag */
		rbsp_bit(&rbsp, &bit); /* cabac_init_flag */
		ue = 0;
		rbsp_uev(&rbsp, &ue); /* five_minus_max_num_merge_cand */
	}
	se = (int)qp - 26;
	rbsp_sev(&rbsp, &se);
	bit = 1;
	rbsp_bit(&rbsp, &bit); /* slice_loop_filter_across_slices_enabled_flag */
	rbsp_trailing_bits(&rbsp); /* HEVC byte_alignment() uses the same bit pattern. */
	return rbsp.error ? rbsp.error : 6 + rbsp.pos / 8;
}

/*
 * The following E213 defaults select a 32x32 CTU, the HEVC transform and
 * intra-prediction search, and normal deblocking/SAO. The address registers
 * are programmed separately for each job.
 */
static const struct {
	u16 reg;
	u32 value;
} ve2_hevc_search[] = {
	{ 0xc00, 0x00000300 }, { 0xb10, 0x08c00000 },
	{ 0xb28, 0x00000000 }, { 0xb2c, 0x90000000 },
	{ 0xb30, 0x0a080604 }, { 0xb34, 0x12100e0c },
	{ 0xb38, 0x1a181614 }, { 0xb74, 0x22201e1c },
	{ 0xc14, 0x05060708 }, { 0xc10, 0x01020304 },
	{ 0xc1c, 0x04030201 }, { 0xc18, 0x08070605 },
	{ 0xc20, 0x00003300 }, { 0xb40, 0x18000014 },
	{ 0xb48, 0x00000000 }, { 0xb4c, 0x00000000 },
	{ 0xbcc, 0x00000000 },
	{ 0xb98, 0x00000000 }, { 0xbd0, 0x00000000 },
	{ 0xbd4, 0x00000000 }, { 0xbd8, 0x00000000 },
	{ 0xbdc, 0x00000000 }, { 0xbe8, 0x00000000 },
	{ 0xbec, 0x00000000 }, { 0xbf0, 0x00000000 },
	{ 0xbf4, 0x00000000 }, { 0xc04, 0x00030405 },
	{ 0xc08, 0x000a0a0a }, { 0xce4, 0x42104210 },
	{ 0xce8, 0x08880888 }, { 0xcec, 0x00101010 },
	{ 0xcf0, 0x00101010 }, { 0xcf4, 0x00101010 },
	{ 0xc24, 0x00010a1e }, { 0xc28, 0x00040810 },
	{ 0xc2c, 0x00030303 }, { 0xc30, 0x00030303 },
	{ 0xc34, 0x001d1e1f }, { 0xc38, 0x00030303 },
	{ 0xc3c, 0x00200020 }, { 0xc40, 0x81110108 },
	{ 0xc44, 0x01060103 }, { 0xc48, 0x04032020 },
	{ 0xb44, 0x0c1e0084 }, { 0xc4c, 0x0303031f },
	{ 0xc50, 0x801e1e1e }, { 0xc54, 0x001e1e1e },
	{ 0xc58, 0x00060504 }, { 0xc5c, 0x0001000d },
	{ 0xc60, 0x000b0009 }, { 0xc64, 0x00020408 },
	{ 0xc68, 0x03050b11 }, { 0xc6c, 0x0204070a },
	{ 0xc70, 0x00000503 }, { 0xc74, 0x10008621 },
	{ 0xc78, 0x24281427 }, { 0xc7c, 0x1c1a101a },
	{ 0xc80, 0x14180c0c }, { 0xcf8, 0x00000000 },
	{ 0xcfc, 0x00000000 }, { 0xcc4, 0x00000000 },
	{ 0xbfc, 0x00000000 }, { 0xbf8, 0x00000000 },
};

/*
 * E213 uses Q6 luma/chroma costs and a Q4 square root for motion search.
 * Match the PPS chroma QP offset of -4 (2^(-4/3) is about 406/1024).
 * Fixed weights make P pictures grow as the requested QP increases.
 */
static void ve2_hevc_lambda(struct ve2_dev *dev, unsigned int qp)
{
	/* Approximate 0.57 * 2^((QP - 12) / 3) in Q6. */
	static const u32 base[] = { 2335, 2942, 3706 };
	u32 luma = (base[qp % 3] << (qp / 3)) >> 10;
	u32 chroma = DIV_ROUND_CLOSEST(luma * 406, 1024);
	u32 root = int_sqrt(4 * luma);

	luma = min_t(u32, luma, GENMASK(17, 0));
	ve2_write(dev, 0xb68, luma);
	ve2_write(dev, 0xb6c, 0x3cc80000 | root);
	ve2_write(dev, 0xb70, 0xff000000 | chroma);
	ve2_write(dev, 0xb94, root);
	ve2_write(dev, 0xc84, luma);
}

int ve2_hevc_encode(struct ve2_ctx *ctx, struct vb2_v4l2_buffer *src,
		   struct vb2_v4l2_buffer *dst)
{
	struct ve2_dev *dev = ctx->dev;
	struct ve2_inter *state = &ctx->inter;
	dma_addr_t reconstruction = state->dma + state->coded_size;
	dma_addr_t work = reconstruction + 2 * state->rec_size;
	unsigned int unit = state->work_unit;
	unsigned int gop = READ_ONCE(ctx->gop->cur.val);
	bool force = xchg(&ctx->force_idr, false);
	unsigned int pos = state->gop_pos;
	bool idr = force || !pos || pos >= gop;
	unsigned int rec_index = idr ? 0 : pos % 2;
	unsigned int ref_index = idr ? 0 : !rec_index;
	unsigned int qp = ve2_frame_qp(ctx, idr);
	dma_addr_t rec = reconstruction + rec_index * state->rec_size;
	dma_addr_t ref = reconstruction + ref_index * state->rec_size;
	unsigned int width_mbs = ctx->raw.plane_fmt[0].bytesperline / 16;
	unsigned int prefix = idr ? state->parameter_size : 0;
	u8 *output = vb2_plane_vaddr(&dst->vb2_buf, 0);
	u8 header[64];
	unsigned int length, i;
	int header_size, ret;
	u32 status;
	u32 para0 = idr ? 0x100 : 0x110;

	if (!output)
		return -EINVAL;
	header_size = ve2_hevc_slice_header(header, idr, pos, qp);
	if (header_size < 0)
		return header_size;

	ve2_engine_enable(dev);
	ve2_write(dev, VE2_AVC_TRIG, VE2_HEVC_MODE);
	ve2_write(dev, VE2_IRQ_STATUS, VE2_IRQ_EVENTS);
	ve2_isp_setup(ctx, &src->vb2_buf, work + VE2_HEVC_ISP * unit, 0x21, 0x00200000);
	ve2_write(dev, VE2_AVC_PARA0, para0);
	ve2_write(dev, VE2_AVC_PARA1,
		  0x001c0000 | (DIV_ROUND_UP(width_mbs, 48) << 10) | qp |
		  (idr ? 0 : BIT(8)));
	for (i = 0; i < ARRAY_SIZE(ve2_hevc_search); i++)
		ve2_write(dev, ve2_hevc_search[i].reg, ve2_hevc_search[i].value);
	if (!idr) {
		unsigned int width_ctus = DIV_ROUND_UP(ctx->raw.width, 32);

		ve2_write(dev, 0xb30, 0x1d1c1b1a);
		ve2_write(dev, 0xb34, 0x21201f1e);
		ve2_write(dev, 0xb38, 0x25242322);
		ve2_write(dev, 0xb74, 0x29282726);
		ve2_write(dev, 0xb48, (6 * width_ctus / 10 << 16) | width_ctus / 10);
		ve2_write(dev, 0xb4c, (32 * width_ctus / 10 << 16) | 26 * width_ctus / 10);
	}

	ve2_hevc_lambda(dev, qp);
	ve2_write(dev, VE2_AVC_STREAM_OFFSET, 0);
	ve2_write(dev, VE2_AVC_STREAM_START, state->dma >> 8);
	ve2_write(dev, VE2_AVC_STREAM_END, (state->dma + state->coded_size - 1) >> 8);
	ve2_write(dev, VE2_AVC_STREAM_MAX, state->coded_size * 8);
	ve2_write(dev, VE2_AVC_REF_Y, ref >> 8);
	ve2_write(dev, VE2_AVC_REF_C, (ref + state->rec_luma) >> 8);
	ve2_write(dev, VE2_AVC_REC_Y, rec >> 8);
	ve2_write(dev, VE2_AVC_REC_C, (rec + state->rec_luma) >> 8);
	ve2_write(dev, VE2_AVC_REF_SUBPIX, (work + ref_index * unit) >> 8);
	ve2_write(dev, VE2_AVC_REC_SUBPIX, (work + rec_index * unit) >> 8);
	ve2_write(dev, VE2_AVC_MB_INFO, (work + VE2_HEVC_MB * unit) >> 8);
	ve2_write(dev, VE2_AVC_LINE, (work + VE2_HEVC_LINE * unit) >> 8);
	ve2_write(dev, 0xb9c, (work + VE2_HEVC_SAO * unit) >> 8);
	ve2_write(dev, 0xb60, (work + (VE2_HEVC_MV0 + ref_index) * unit) >> 8);
	ve2_write(dev, 0xb64, (work + (VE2_HEVC_MV0 + rec_index) * unit) >> 8);
	ve2_write(dev, 0xba8, (work + VE2_HEVC_DEBLOCK * unit) >> 8);
	ve2_write(dev, 0xb3c, idr ? 0 : (work + VE2_HEVC_MV_TMP * unit) >> 8);

	/* HEVC takes a complete byte-aligned slice header through the bit writer. */
	ve2_write(dev, VE2_AVC_PARA0, para0 | VE2_HEVC_PUT_HEADER);
	for (i = 0; i < header_size; i++) {
		ret = readl_poll_timeout(dev->regs + VE2_IRQ_STATUS, status,
					 status & VE2_AVC_WRITER_READY, 1, 10000);
		if (ret)
			goto stop;
		ve2_write(dev, VE2_AVC_PUT_BITS, header[i]);
		ve2_write(dev, VE2_AVC_TRIG, VE2_HEVC_MODE | (8 << 8) | VE2_AVC_TRIG_PUT_BITS);
	}
	ve2_write(dev, VE2_AVC_PARA0, para0);

	ret = ve2_engine_run(dev, VE2_HEVC_MODE | VE2_AVC_TRIG_START);
	if (ret)
		goto stop;
	length = DIV_ROUND_UP(ve2_read(dev, VE2_AVC_STREAM_BITS), 8);
	if (length <= header_size || length > state->coded_size ||
	    length + prefix > vb2_plane_size(&dst->vb2_buf, 0)) {
		ret = -ENOSPC;
		goto stop;
	}
	memcpy(output, state->parameter_sets, prefix);
	memcpy(output + prefix, state->memory, length);
	vb2_set_plane_payload(&dst->vb2_buf, 0, prefix + length);
	dst->flags |= idr ? V4L2_BUF_FLAG_KEYFRAME : V4L2_BUF_FLAG_PFRAME;
	state->gop_pos = idr ? 1 : pos + 1;
stop:
	ve2_engine_stop(dev);
	if (ret)
		WRITE_ONCE(ctx->force_idr, true);
	return ret;
}
