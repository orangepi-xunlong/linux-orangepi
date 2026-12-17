// SPDX-License-Identifier: GPL-2.0-only
/*
 * Allwinner E213 AVC.
 * The block and bit-writer layout follows the Cedrus H.264 encoder
 * by Bootlin and Arun Iyengar. The E213 uses a CPU-written slice prefix.
 */
#include <linux/bitfield.h>
#include <linux/iopoll.h>
#include <linux/sizes.h>
#include <media/videobuf2-dma-contig.h>

#include <media/v4l2-nal-h264.h>
#include <media/v4l2-nal-rbsp.h>
#include "sun60i-ve2.h"

#define VE2_AVC_ME 0xb10
#define VE2_AVC_ME_DISABLE_MV_OUT BIT(16)
#define VE2_AVC_CABAC BIT(8)
#define VE2_AVC_CABAC_INIT_1 BIT(10)
#define VE2_AVC_SLICE_P BIT(4)
#define VE2_FRAME_NUM_BITS 12
#define VE2_MAX_FRAME_NUM BIT(VE2_FRAME_NUM_BITS)

static int ve2_parameter_sets(struct ve2_ctx *ctx)
{
	struct ve2_inter *avc = &ctx->inter;
	struct nal_h264_sps *sps;
	struct nal_h264_pps pps = {
		.entropy_coding_mode_flag = 1,
		.deblocking_filter_control_present_flag = 1,
		.transform_8x8_mode_flag = 1,
	};
	ssize_t sz, second;
	unsigned int w = ctx->raw.width, h = ctx->raw.height;

	sps = kzalloc_obj(*sps);
	if (!sps)
		return -ENOMEM;
	sps->profile_idc = 100;
	sps->level_idc = nal_h264_level(ctx->avc_level->cur.val);
	sps->chroma_format_idc = 1;
	sps->log2_max_frame_num_minus4 = VE2_FRAME_NUM_BITS - 4;
	sps->pic_order_cnt_type = 0;
	sps->log2_max_pic_order_cnt_lsb_minus4 = VE2_FRAME_NUM_BITS - 4;
	sps->max_num_ref_frames = 1;
	sps->frame_mbs_only_flag = 1;
	sps->pic_width_in_mbs_minus1 = DIV_ROUND_UP(w, 16) - 1;
	sps->pic_height_in_map_units_minus1 = DIV_ROUND_UP(h, 16) - 1;
	sps->crop_right = (ALIGN(w, 16) - w) / 2;
	sps->crop_bottom = (ALIGN(h, 16) - h) / 2;
	sps->frame_cropping_flag = !!(sps->crop_right | sps->crop_bottom);
	sps->vui_parameters_present_flag = 1;
	sps->vui.video_signal_type_present_flag = 1;
	sps->vui.video_format = 5; /* Unspecified */
	sps->vui.video_full_range_flag = nal_h264_full_range(ctx->raw.quantization);
	sps->vui.colour_description_present_flag = 1;
	sps->vui.colour_primaries = nal_h264_color_primaries(ctx->raw.colorspace);
	sps->vui.transfer_characteristics =
		nal_h264_transfer_characteristics(ctx->raw.colorspace, ctx->raw.xfer_func);
	sps->vui.matrix_coefficients =
		nal_h264_matrix_coeffs(ctx->raw.colorspace, ctx->raw.ycbcr_enc);

	/* H.273 assigns sRGB the BT.709 primaries and IEC 61966-2-1 curve. */
	if (ctx->raw.colorspace == V4L2_COLORSPACE_SRGB ||
	    ctx->raw.colorspace == V4L2_COLORSPACE_JPEG) {
		sps->vui.colour_primaries = 1;
		if (ctx->raw.xfer_func == V4L2_XFER_FUNC_DEFAULT ||
		    ctx->raw.xfer_func == V4L2_XFER_FUNC_SRGB)
			sps->vui.transfer_characteristics = 13;
	}
	sps->vui.timing_info_present_flag = 1;
	sps->vui.num_units_in_tick = ctx->timeperframe.numerator;
	sps->vui.time_scale = 2 * ctx->timeperframe.denominator;
	sps->vui.fixed_frame_rate_flag = 1;
	sps->vui.bitstream_restriction_flag = 1;
	sps->vui.motion_vectors_over_pic_boundaries_flag = 1;
	sps->vui.log2_max_mv_length_horizontal = 16;
	sps->vui.log21_max_mv_length_vertical = 16;
	sps->vui.max_dec_frame_buffering = 1;
	sz = nal_h264_write_sps(ctx->dev->dev, avc->parameter_sets,
				sizeof(avc->parameter_sets), sps);
	kfree(sps);
	if (sz < 0)
		return sz;

	second = nal_h264_write_pps(ctx->dev->dev, avc->parameter_sets + sz,
				    sizeof(avc->parameter_sets) - sz, &pps);
	if (second < 0)
		return second;
	avc->parameter_size = sz + second;
	return 0;
}

int ve2_h264_start(struct ve2_ctx *ctx)
{
	int ret = ve2_parameter_sets(ctx);

	if (ret)
		return ret;
	return ve2_inter_alloc(ctx, 7);
}

/*
 * The E213 uses an Annex B prefix supplied in memory and takes the remaining
 * partial byte through PUT_BITS. CABAC adds its own alignment at the
 * hardware boundary. This differs from writing the entire header to the FIFO.
 */
static int ve2_slice_prefix(struct ve2_ctx *ctx, bool idr, unsigned int qp,
			    unsigned int *tail, unsigned int *tail_bits)
{
	struct ve2_inter *avc = &ctx->inter;
	u8 *data = avc->memory;
	struct rbsp rbsp;
	unsigned int value;
	int bit, signed_value, counter;

	data[0] = data[1] = data[2] = 0;
	data[3] = 1;
	data[4] = idr ? 0x65 : 0x41;
	rbsp_init(&rbsp, data + 5, 59, &nal_rbsp_write_ops);

	value = 0;
	rbsp_uev(&rbsp, &value); /* first_mb_in_slice */
	value = idr ? 7 : 5;
	rbsp_uev(&rbsp, &value);
	value = 0;
	rbsp_uev(&rbsp, &value); /* pic_parameter_set_id */
	counter = avc->frame_num;
	rbsp_bits(&rbsp, VE2_FRAME_NUM_BITS, &counter);
	if (idr) {
		value = avc->idr_id;
		rbsp_uev(&rbsp, &value);
	}
	counter = (avc->frame_num * 2) & (VE2_MAX_FRAME_NUM - 1);
	rbsp_bits(&rbsp, VE2_FRAME_NUM_BITS, &counter);

	bit = 0;
	if (idr) {
		rbsp_bit(&rbsp, &bit); /* no_output_of_prior_pics_flag */
		rbsp_bit(&rbsp, &bit); /* long_term_reference_flag */
	} else {
		rbsp_bit(&rbsp, &bit); /* num_ref_idx_active_override_flag */
		rbsp_bit(&rbsp, &bit); /* ref_pic_list_modification_flag_l0 */
		rbsp_bit(&rbsp, &bit); /* adaptive_ref_pic_marking_mode_flag */
		value = 1;
		rbsp_uev(&rbsp, &value); /* cabac_init_idc */
	}

	signed_value = (int)qp - 26;
	rbsp_sev(&rbsp, &signed_value);
	value = 0;
	rbsp_uev(&rbsp, &value); /* disable_deblocking_filter_idc */
	signed_value = 0;
	rbsp_sev(&rbsp, &signed_value);
	rbsp_sev(&rbsp, &signed_value);
	if (rbsp.error)
		return rbsp.error;

	*tail_bits = rbsp.pos % 8;
	*tail = *tail_bits ? data[5 + rbsp.pos / 8] >> (8 - *tail_bits) : 0;
	/* The bit writer owns this byte and the remaining output. */
	data[5 + rbsp.pos / 8] = 0;
	return 5 + rbsp.pos / 8;
}

int ve2_h264_encode(struct ve2_ctx *ctx, struct vb2_v4l2_buffer *src,
		   struct vb2_v4l2_buffer *dst)
{
	struct ve2_dev *dev = ctx->dev;
	struct ve2_inter *avc = &ctx->inter;
	dma_addr_t work = avc->dma + avc->coded_size + 2 * avc->rec_size;
	unsigned int tail, tail_bits, length, parameter_size, width_mbs;
	unsigned int unit = avc->work_unit;
	unsigned int gop = READ_ONCE(ctx->gop->cur.val);
	dma_addr_t rec, ref, subpix, ref_subpix;
	bool forced = xchg(&ctx->force_idr, false);
	bool idr = forced || avc->gop_pos == 0 || avc->gop_pos >= gop;
	unsigned int qp = ve2_frame_qp(ctx, idr);
	u32 status, para0;
	u8 *output = vb2_plane_vaddr(&dst->vb2_buf, 0);
	int header, ret;

	if (!output)
		return -EINVAL;
	if (idr) {
		avc->gop_pos = 0;
		avc->frame_num = 0;
	}
	header = ve2_slice_prefix(ctx, idr, qp, &tail, &tail_bits);
	if (header < 0)
		return header;

	rec = avc->dma + avc->coded_size;
	subpix = work + 2 * unit;
	if (avc->gop_pos & 1) {
		rec += avc->rec_size;
		subpix += unit;
	}
	ref = idr ? rec : avc->dma + avc->coded_size +
		(!(avc->gop_pos & 1) ? avc->rec_size : 0);
	ref_subpix = idr ? subpix : work + 2 * unit +
		(!(avc->gop_pos & 1) ? unit : 0);
	width_mbs = ctx->raw.plane_fmt[0].bytesperline / 16;

	ve2_engine_enable(dev);
	ve2_isp_setup(ctx, &src->vb2_buf, work + 6 * unit, 0x21, 0x00200000);
	ve2_write(dev, VE2_IRQ_STATUS, VE2_IRQ_EVENTS);
	ve2_write(dev, 0xb44, 0x0c1e0000);
	ve2_write(dev, 0xb9c, (work + 4 * unit) >> 8);
	ve2_write(dev, 0xb30, 0x0a080604);
	ve2_write(dev, 0xb34, 0x12100e0c);
	ve2_write(dev, 0xb38, 0x1a181614);
	ve2_write(dev, 0xb74, 0x22201e1c);
	ve2_write(dev, 0xc14, 0x05060708);
	ve2_write(dev, 0xc10, 0x01020304);
	ve2_write(dev, 0xc1c, 0x04030201);
	ve2_write(dev, 0xc18, 0x08070605);
	ve2_write(dev, 0xc20, 0x3300);
	ve2_write(dev, VE2_AVC_PARA1, (DIV_ROUND_UP(width_mbs, 48) << 10) | qp);
	ve2_write(dev, 0xb48, (6 * width_mbs / 10 << 16) | (width_mbs / 10));
	ve2_write(dev, 0xb4c, (32 * width_mbs / 10 << 16) | (26 * width_mbs / 10));
	ve2_write(dev, 0xb40, 0x74000000 | width_mbs);
	ve2_write(dev, 0xb2c, 0x80001900);
	ve2_write(dev, VE2_AVC_STREAM_OFFSET, 0);
	ve2_write(dev, VE2_AVC_STREAM_START, avc->dma >> 8);
	ve2_write(dev, VE2_AVC_STREAM_END,
		  (avc->dma + avc->coded_size - 1) >> 8);
	ve2_write(dev, VE2_AVC_STREAM_MAX, avc->coded_size * 8);
	ve2_write(dev, VE2_AVC_REF_Y, ref >> 8);
	ve2_write(dev, VE2_AVC_REF_C, (ref + avc->rec_luma) >> 8);
	ve2_write(dev, VE2_AVC_REC_Y, rec >> 8);
	ve2_write(dev, VE2_AVC_REC_C, (rec + avc->rec_luma) >> 8);
	ve2_write(dev, VE2_AVC_REF_SUBPIX, ref_subpix >> 8);
	ve2_write(dev, VE2_AVC_REC_SUBPIX, subpix >> 8);
	ve2_write(dev, VE2_AVC_MB_INFO, work >> 8);
	ve2_write(dev, VE2_AVC_LINE, (work + unit) >> 8);
	ve2_write(dev, 0xb28, 0);

	para0 = VE2_AVC_CABAC | (idr ? 0 : VE2_AVC_CABAC_INIT_1 | VE2_AVC_SLICE_P);
	ve2_write(dev, VE2_AVC_PARA0, VE2_AVC_CABAC |
		  (idr ? VE2_AVC_CABAC_INIT_1 : 0));
	ve2_write(dev, VE2_AVC_STREAM_OFFSET, header * 8);
	ve2_write(dev, VE2_AVC_STREAM_START, avc->dma >> 8);
	ve2_write(dev, VE2_AVC_STREAM_END,
		  (avc->dma + avc->coded_size - 1) >> 8);
	ve2_write(dev, VE2_AVC_STREAM_MAX, avc->coded_size * 8);
	dma_wmb();
	if (tail_bits) {
		ret = readl_poll_timeout(dev->regs + VE2_IRQ_STATUS, status,
					 status & VE2_AVC_WRITER_READY, 1, 10000);
		if (ret)
			goto stop;
		dev_dbg(dev->dev, "AVC slice offset %d, %u bits %#x, QP %u, IDR %d\n",
			header, tail_bits, tail, qp, idr);
		ve2_write(dev, VE2_AVC_PUT_BITS, tail);
		ve2_write(dev, VE2_AVC_TRIG, tail_bits << 8 | VE2_AVC_TRIG_PUT_BITS);
	}
	ve2_write(dev, VE2_AVC_PARA0, para0);
	ve2_write(dev, VE2_AVC_PARA2, 0);
	ve2_write(dev, 0xb24, 0);
	ve2_write(dev, 0xb60, (work + 5 * unit) >> 8);
	/* V4L2 does not export a per-macroblock motion vector map. */
	ve2_write(dev, VE2_AVC_ME, 0x08001200 | VE2_AVC_ME_DISABLE_MV_OUT);
	ret = ve2_engine_run(dev, VE2_AVC_TRIG_START);
	if (ret)
		goto stop;

	length = DIV_ROUND_UP(ve2_read(dev, VE2_AVC_STREAM_BITS), 8);
	parameter_size = idr ? avc->parameter_size : 0;
	if (!length || length > avc->coded_size ||
	    length + parameter_size > vb2_plane_size(&dst->vb2_buf, 0)) {
		ret = -ENOSPC;
		goto stop;
	}
	memcpy(output, avc->parameter_sets, parameter_size);
	memcpy(output + parameter_size, avc->memory, length);
	vb2_set_plane_payload(&dst->vb2_buf, 0, parameter_size + length);
	dst->flags |= idr ? V4L2_BUF_FLAG_KEYFRAME : V4L2_BUF_FLAG_PFRAME;
	avc->gop_pos++;
	avc->frame_num = (avc->frame_num + 1) & (VE2_MAX_FRAME_NUM - 1);
	if (idr)
		avc->idr_id ^= 1;
	ret = 0;
stop:
	ve2_engine_stop(dev);
	if (ret) {
		WRITE_ONCE(ctx->force_idr, true);
		dev_err_ratelimited(dev->dev, "AVC encode failed: %d, IRQ status %#x\n",
				    ret, READ_ONCE(dev->status));
	}
	return ret;
}
