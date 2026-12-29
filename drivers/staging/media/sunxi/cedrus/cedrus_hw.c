// SPDX-License-Identifier: GPL-2.0
/*
 * Cedrus VPU driver
 *
 * Copyright (C) 2016 Florent Revest <florent.revest@free-electrons.com>
 * Copyright (C) 2018 Paul Kocialkowski <paul.kocialkowski@bootlin.com>
 * Copyright (C) 2018 Bootlin
 *
 * Based on the vim2m driver, that is:
 *
 * Copyright (c) 2009-2010 Samsung Electronics Co., Ltd.
 * Pawel Osciak, <pawel@osciak.com>
 * Marek Szyprowski, <m.szyprowski@samsung.com>
 */

#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/clk.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/mfd/syscon.h>
#include <linux/reset.h>
#include <linux/soc/sunxi/sunxi_sram.h>

#include <media/videobuf2-core.h>
#include <media/v4l2-mem2mem.h>

#include "cedrus.h"
#include "cedrus_hw.h"
#include "cedrus_regs.h"

int cedrus_prepare_engine(struct cedrus_ctx *ctx)
{
	struct cedrus_dev *dev = ctx->dev;
	u32 codec = ctx->src_fmt.pixelformat;
	int ret;

	/* VP9 and HEVC share a register bank but program different registers. */
	if (dev->last_codec && dev->last_codec != codec &&
	    (dev->last_codec == V4L2_PIX_FMT_VP9_FRAME ||
	     codec == V4L2_PIX_FMT_VP9_FRAME)) {
		ret = reset_control_reset(dev->rstc);
		if (ret)
			return ret;
	}

	dev->last_codec = codec;
	return 0;
}

static bool cedrus_use_afbc(const struct v4l2_pix_format *fmt)
{
	/* Linear P010 still uses a private compressed reference surface. */
	return cedrus_is_afbc(fmt->pixelformat) ||
	       (fmt->pixelformat == V4L2_PIX_FMT_P010 && fmt->width >= 3840);
}

int cedrus_engine_enable(struct cedrus_ctx *ctx)
{
	u32 reg = 0;

	/*
	 * FIXME: This is only valid on 32-bits DDR's, we should test
	 * it on the A13/A33.
	 */
	reg |= VE_MODE_REC_WR_MODE_2MB;
	reg |= VE_MODE_DDR_MODE_BW_128;

	switch (ctx->src_fmt.pixelformat) {
	case V4L2_PIX_FMT_MPEG2_SLICE:
		reg |= VE_MODE_DEC_MPEG;
		break;

	/* H.264 and VP8 both use the same decoding mode bit. */
	case V4L2_PIX_FMT_H264_SLICE:
	case V4L2_PIX_FMT_VP8_FRAME:
		reg |= VE_MODE_DEC_H264;
		break;

	/* VP9 runs on the H.265 engine, in its register block. */
	case V4L2_PIX_FMT_HEVC_SLICE:
	case V4L2_PIX_FMT_VP9_FRAME:
		reg |= VE_MODE_DEC_H265;
		break;

	default:
		return -EINVAL;
	}

	if (ctx->src_fmt.width == 4096)
		reg |= VE_MODE_PIC_WIDTH_IS_4096;
	if (ctx->src_fmt.width > 2048)
		reg |= VE_MODE_PIC_WIDTH_MORE_2048;

	if (cedrus_use_afbc(&ctx->dst_fmt) ||
	    (ctx->src_fmt.pixelformat == V4L2_PIX_FMT_H264_SLICE &&
	     ctx->codec.h264.afbc) ||
	    (ctx->src_fmt.pixelformat == V4L2_PIX_FMT_VP9_FRAME &&
	     ctx->codec.vp9.afbc))
		reg |= VE_MODE_A733_AFBC;

	cedrus_write(ctx->dev, VE_MODE, reg);

	return 0;
}

void cedrus_engine_disable(struct cedrus_dev *dev)
{
	cedrus_write(dev, VE_MODE, VE_MODE_DISABLED);
}

void cedrus_dst_format_set(struct cedrus_dev *dev,
			   struct v4l2_pix_format *fmt)
{
	unsigned int stride = fmt->bytesperline;
	unsigned int height = fmt->height;
	u32 chroma_size;
	u32 reg;

	switch (fmt->pixelformat) {
	case V4L2_PIX_FMT_AFBC_YUV420_16x16_SPLIT:
	case V4L2_PIX_FMT_AFBC_YUV420_16x16_10_SPLIT:
		/* The native stride is programmed by cedrus_afbc_output(). */
		return;
	case V4L2_PIX_FMT_NV12:
	case V4L2_PIX_FMT_NV21:
	case V4L2_PIX_FMT_YUV420:
	case V4L2_PIX_FMT_YVU420:
		chroma_size = stride * height / 2;

		switch (fmt->pixelformat) {
		case V4L2_PIX_FMT_NV12:
			reg = VE_PRIMARY_OUT_FMT_NV12;
			break;
		case V4L2_PIX_FMT_NV21:
			reg = VE_PRIMARY_OUT_FMT_NV21;
			break;
		case V4L2_PIX_FMT_YUV420:
			reg = VE_PRIMARY_OUT_FMT_YU12;
			break;
		case V4L2_PIX_FMT_YVU420:
		default:
			reg = VE_PRIMARY_OUT_FMT_YV12;
			break;
		}
		cedrus_write(dev, VE_PRIMARY_OUT_FMT, reg);

		reg = chroma_size / 2;
		cedrus_write(dev, VE_PRIMARY_CHROMA_BUF_LEN, reg);

		reg = VE_PRIMARY_FB_LINE_STRIDE_LUMA(stride) |
		      VE_PRIMARY_FB_LINE_STRIDE_CHROMA(stride / 2);
		cedrus_write(dev, VE_PRIMARY_FB_LINE_STRIDE, reg);

		break;
	case V4L2_PIX_FMT_NV12_32L32:
	default:
		reg = VE_PRIMARY_OUT_FMT_TILED_32_NV12;
		cedrus_write(dev, VE_PRIMARY_OUT_FMT, reg);

		reg = VE_SECONDARY_OUT_FMT_TILED_32_NV12;
		cedrus_write(dev, VE_CHROMA_BUF_LEN, reg);

		break;
	}
}

static irqreturn_t cedrus_irq(int irq, void *data)
{
	struct cedrus_dev *dev = data;
	struct cedrus_ctx *ctx;
	enum vb2_buffer_state state;
	enum cedrus_irq_status status;

	/*
	 * If cancel_delayed_work returns false it means watchdog already
	 * executed and finished the job.
	 */
	if (!cancel_delayed_work(&dev->watchdog_work))
		return IRQ_HANDLED;

	ctx = v4l2_m2m_get_curr_priv(dev->m2m_dev);
	if (!ctx) {
		v4l2_err(&dev->v4l2_dev,
			 "Instance released before the end of transaction\n");
		return IRQ_NONE;
	}

	status = ctx->current_codec->irq_status(ctx);
	if (status == CEDRUS_IRQ_NONE)
		return IRQ_NONE;

	ctx->current_codec->irq_disable(ctx);
	ctx->current_codec->irq_clear(ctx);

	if (status == CEDRUS_IRQ_ERROR)
		state = VB2_BUF_STATE_ERROR;
	else
		state = VB2_BUF_STATE_DONE;

	v4l2_m2m_buf_done_and_job_finish(ctx->dev->m2m_dev, ctx->fh.m2m_ctx,
					 state);

	return IRQ_HANDLED;
}

void cedrus_watchdog(struct work_struct *work)
{
	struct cedrus_dev *dev;
	struct cedrus_ctx *ctx;

	dev = container_of(to_delayed_work(work),
			   struct cedrus_dev, watchdog_work);

	ctx = v4l2_m2m_get_curr_priv(dev->m2m_dev);
	if (!ctx)
		return;

	v4l2_err(&dev->v4l2_dev, "frame processing timed out!\n");
	reset_control_reset(dev->rstc);
	v4l2_m2m_buf_done_and_job_finish(ctx->dev->m2m_dev, ctx->fh.m2m_ctx,
					 VB2_BUF_STATE_ERROR);
}

/*
 * The primary output is read back by the decoder as a reference. Follow
 * CedarC 2.0 fbm.c for the worst-case A733 10-bit allocation: 16-byte
 * header and 512-byte body per 16x16 block, four top padding lines, a
 * 32-byte prefix and 1 KiB alignment slack. Reserve the low bits too.
 * The secondary output is always a standard linear P010 image.
 */
static u32 cedrus_afbc_size(const struct v4l2_pix_format *fmt)
{
	unsigned int blocks = DIV_ROUND_UP(fmt->width, 16) *
			      DIV_ROUND_UP(fmt->height + 4, 16);

	return blocks * (512 + 16) + 32 + SZ_1K;
}

static unsigned int cedrus_2bit_stride(unsigned int width)
{
	return ALIGN(DIV_ROUND_UP(width, 4), 32);
}

size_t cedrus_recon_size(const struct v4l2_pix_format *fmt)
{
	size_t size = cedrus_2bit_stride(fmt->width) * fmt->height * 3 / 2;

	if (cedrus_use_afbc(fmt))
		return size + cedrus_afbc_size(fmt);

	return size + ALIGN(fmt->width, 64) * fmt->height * 3 / 2;
}

dma_addr_t cedrus_recon_addr(struct cedrus_ctx *ctx, struct vb2_buffer *buf,
			     unsigned int plane)
{
	const struct v4l2_pix_format *fmt = &ctx->dst_fmt;
	struct cedrus_buffer *pic;

	if (!buf)
		return 0;

	if (cedrus_is_afbc(fmt->pixelformat))
		return cedrus_dst_buf_addr(ctx, buf, 0) +
		       ALIGN(fmt->width, 64) * ctx->src_fmt.height * plane;

	if (fmt->pixelformat != V4L2_PIX_FMT_P010 &&
	    !(ctx->src_fmt.pixelformat == V4L2_PIX_FMT_VP9_FRAME &&
	      ctx->codec.vp9.afbc))
		return cedrus_dst_buf_addr(ctx, buf, plane);

	pic = vb2_to_cedrus_buffer(buf);
	if (!pic->recon)
		return 0;

	return pic->recon_dma + ALIGN(fmt->width, 64) * fmt->height * plane;
}

size_t cedrus_afbc8_size(const struct v4l2_pix_format *fmt)
{
	unsigned int blocks;

	/*
	 * Sparse 16x16 8-bit 4:2:0. The VE adds four lines to the header
	 * grid and uses a 384-byte slot per block. Leave 1 KiB for body
	 * alignment. The private NV12 path may append a scaler line buffer.
	 */
	blocks = DIV_ROUND_UP(fmt->width, 16) * DIV_ROUND_UP(fmt->height + 4, 16);
	return ALIGN(blocks * (16 + 384) + 32 + SZ_1K, SZ_1K);
}

int cedrus_alloc_afbc8(struct cedrus_ctx *ctx, struct cedrus_buffer *buf,
		       size_t extra)
{
	const struct v4l2_pix_format *fmt = &ctx->dst_fmt;
	size_t size = cedrus_afbc8_size(fmt) + extra;

	if (buf->recon)
		return buf->recon_size >= size ? 0 : -EINVAL;

	buf->recon_size = size;
	buf->recon = dma_alloc_attrs(ctx->dev->dev, buf->recon_size, &buf->recon_dma,
				     GFP_KERNEL, DMA_ATTR_NO_KERNEL_MAPPING);
	return buf->recon ? 0 : -ENOMEM;
}

void cedrus_nv12_output(struct cedrus_ctx *ctx, struct vb2_buffer *dst,
			dma_addr_t line)
{
	struct cedrus_dev *dev = ctx->dev;
	u32 pitch = ctx->dst_fmt.bytesperline;
	u32 size = (ctx->dst_fmt.width << 16) | ctx->dst_fmt.height;
	unsigned int i;

	cedrus_write(dev, VE_SECONDARY_FB_LINE_STRIDE,
		     VE_PRIMARY_FB_LINE_STRIDE_LUMA(pitch) |
		     VE_PRIMARY_FB_LINE_STRIDE_CHROMA(pitch / 2));
	cedrus_write(dev, VE_CHROMA_BUF_LEN, VE_SECONDARY_OUT_FMT_EXT |
		     VE_CHROMA_BUF_LEN_SDRT(pitch * ctx->dst_fmt.height / 4));
	cedrus_write(dev, VE_PRIMARY_OUT_FMT,
		     VE_PRIMARY_OUT_FMT_NV12 | VE_SECONDARY_OUT_FMT_EXT_NV12);

	if (ctx->src_fmt.pixelformat == V4L2_PIX_FMT_VP9_FRAME) {
		/* The VP9 engine uses the HEVC register bank and 256-byte units. */
		cedrus_write(dev, VE_DEC_H265_SDRT_LUMA_ADDR,
			     cedrus_dst_buf_addr(ctx, dst, 0) >> 8);
		cedrus_write(dev, VE_DEC_H265_SDRT_CHROMA_ADDR,
			     cedrus_dst_buf_addr(ctx, dst, 1) >> 8);
		cedrus_write(dev, VE_DEC_H265_10BIT_CONFIGURE, 0);
	} else {
		cedrus_write(dev, VE_H264_SDROT_LUMA_ADDR, cedrus_dst_buf_addr(ctx, dst, 0));
		cedrus_write(dev, VE_H264_SDROT_CHROMA_ADDR, cedrus_dst_buf_addr(ctx, dst, 1));
	}

	/* Even a 1:1 secondary output goes through the A733 scaler. */
	cedrus_write(dev, VE_SCALER_INPUT_SIZE, size);
	cedrus_write(dev, VE_SCALER_OUTPUT_SIZE, size);
	cedrus_write(dev, VE_SCALER_STEP, VE_SCALER_STEP_UNITY);
	cedrus_write(dev, VE_SCALER_INV_STEP, VE_SCALER_STEP_UNITY);
	cedrus_write(dev, VE_SCALER_LINE_BUFFER, line >> 8);
	cedrus_write(dev, VE_SCALER_COEF_IDX, VE_SCALER_COEF_IDX_INIT);
	for (i = 0; i < 64; i++)
		cedrus_write(dev, VE_SCALER_COEF_DATA, VE_SCALER_COEF_PASSTHROUGH);
	cedrus_write(dev, VE_H264_CTRL, cedrus_read(dev, VE_H264_CTRL) |
		     VE_H264_CTRL_SECOND_OUT);
}

void cedrus_afbc_output(struct cedrus_ctx *ctx)
{
	struct cedrus_dev *dev = ctx->dev;
	struct v4l2_pix_format recon = ctx->src_fmt;

	/* The first output is the AFBC buffer itself. No linear writeback. */
	recon.pixelformat = V4L2_PIX_FMT_NV12;
	recon.bytesperline = ALIGN(recon.width, 64);
	cedrus_dst_format_set(dev, &recon);
	if (ctx->src_fmt.pixelformat == V4L2_PIX_FMT_H264_SLICE)
		return;

	cedrus_write(dev, VE_DEC_H265_SDRT_CTRL, 0);
	if (ctx->dst_fmt.pixelformat == V4L2_PIX_FMT_AFBC_YUV420_16x16_SPLIT) {
		cedrus_write(dev, VE_DEC_H265_10BIT_CONFIGURE, 0);
		return;
	}
	cedrus_write(dev, VE_DEC_H265_OFFSET_ADDR_FIRST_OUT, cedrus_afbc_size(&recon));
	cedrus_write(dev, VE_DEC_H265_10BIT_CONFIGURE, cedrus_2bit_stride(recon.width));
}

void cedrus_p010_output(struct cedrus_ctx *ctx, struct vb2_buffer *buf,
			unsigned int width, unsigned int height, dma_addr_t scaler_dma)
{
	const struct v4l2_pix_format *fmt = &ctx->dst_fmt;
	struct cedrus_dev *dev = ctx->dev;
	u32 dimensions = width << 16 | height;
	u32 out = dimensions, step = VE_SCALER_STEP_UNITY;
	u32 inverse = VE_SCALER_STEP_UNITY, coef = VE_SCALER_COEF_PASSTHROUGH;
	unsigned int stride = fmt->bytesperline;
	struct v4l2_pix_format recon = *fmt;
	unsigned int i;

	recon.pixelformat = V4L2_PIX_FMT_NV12;
	recon.bytesperline = ALIGN(fmt->width, 64);
	cedrus_dst_format_set(dev, &recon);

	cedrus_write(dev, VE_SECONDARY_FB_LINE_STRIDE,
		     VE_PRIMARY_FB_LINE_STRIDE_LUMA(stride) |
		     VE_PRIMARY_FB_LINE_STRIDE_CHROMA(stride));
	cedrus_write(dev, VE_CHROMA_BUF_LEN, VE_SECONDARY_OUT_FMT_EXT |
		     VE_CHROMA_BUF_LEN_SDRT(stride * fmt->height / 2));
	cedrus_write(dev, VE_PRIMARY_OUT_FMT,
		     VE_PRIMARY_OUT_FMT_NV12 | VE_SECONDARY_OUT_FMT_EXT_NV12);
	cedrus_write(dev, VE_DEC_H265_SDRT_LUMA_ADDR,
		     cedrus_dst_buf_addr(ctx, buf, 0) >> 8);
	cedrus_write(dev, VE_DEC_H265_SDRT_CHROMA_ADDR,
		     cedrus_dst_buf_addr(ctx, buf, 1) >> 8);

	cedrus_write(dev, VE_DEC_H265_OFFSET_ADDR_FIRST_OUT,
		     cedrus_use_afbc(fmt) ? cedrus_afbc_size(fmt) :
		     recon.bytesperline * (fmt->height + ALIGN(height, 8) / 2));
	cedrus_write(dev, VE_DEC_H265_10BIT_CONFIGURE, VE_DEC_H265_A733_P010 |
		     cedrus_2bit_stride(fmt->width));

	/* A733 routes the secondary output through the scaler even at 1:1. */
	if (ctx->compose_half) {
		/* Q12 ratios minus one, two-tap Q7 box filter in both axes. */
		out = (width / 2) << 16 | (height / 2);
		step = VE_SCALER_STEP_DOUBLE;
		inverse = VE_SCALER_STEP_HALF;
		coef = VE_SCALER_COEF_BOX;
	}
	cedrus_write(dev, VE_SCALER_INPUT_SIZE, dimensions);
	cedrus_write(dev, VE_SCALER_OUTPUT_SIZE, out);
	cedrus_write(dev, VE_SCALER_STEP, step);
	cedrus_write(dev, VE_SCALER_INV_STEP, inverse);
	cedrus_write(dev, VE_SCALER_LINE_BUFFER, scaler_dma >> 8);
	cedrus_write(dev, VE_SCALER_COEF_IDX, VE_SCALER_COEF_IDX_INIT);
	/* 32 phase coefficients for each of the two scaler axes. */
	for (i = 0; i < 64; i++)
		cedrus_write(dev, VE_SCALER_COEF_DATA, coef);
}

int cedrus_hw_suspend(struct device *device)
{
	struct cedrus_dev *dev = dev_get_drvdata(device);

	clk_disable_unprepare(dev->ram_clk);
	clk_disable_unprepare(dev->mod_clk);
	clk_disable_unprepare(dev->ahb_clk);

	reset_control_assert(dev->rstc);

	return 0;
}

int cedrus_hw_resume(struct device *device)
{
	struct cedrus_dev *dev = dev_get_drvdata(device);
	int ret;

	ret = reset_control_reset(dev->rstc);
	if (ret) {
		dev_err(dev->dev, "Failed to apply reset\n");

		return ret;
	}

	dev->last_codec = 0;

	ret = clk_prepare_enable(dev->ahb_clk);
	if (ret) {
		dev_err(dev->dev, "Failed to enable AHB clock\n");

		goto err_rst;
	}

	ret = clk_prepare_enable(dev->mod_clk);
	if (ret) {
		dev_err(dev->dev, "Failed to enable MOD clock\n");

		goto err_ahb_clk;
	}

	ret = clk_prepare_enable(dev->ram_clk);
	if (ret) {
		dev_err(dev->dev, "Failed to enable RAM clock\n");

		goto err_mod_clk;
	}

	return 0;

err_mod_clk:
	clk_disable_unprepare(dev->mod_clk);
err_ahb_clk:
	clk_disable_unprepare(dev->ahb_clk);
err_rst:
	reset_control_assert(dev->rstc);

	return ret;
}

static int cedrus_claim_sram(struct device *dev, const struct cedrus_variant *variant)
{
	struct regmap *syscon;
	int ret;

	if (!variant->syscon_sram_mux)
		return sunxi_sram_claim(dev);

	/* A733 selects the decoder SRAM bank and clears its boot-mode mux. */
	syscon = syscon_regmap_lookup_by_phandle(dev->of_node, "allwinner,sram-control");
	if (IS_ERR(syscon))
		return PTR_ERR(syscon);

	ret = regmap_clear_bits(syscon, 0x0, BIT(0));
	if (ret)
		return ret;

	return regmap_clear_bits(syscon, 0x4, BIT(24));
}

int cedrus_hw_probe(struct cedrus_dev *dev)
{
	const struct cedrus_variant *variant;
	int irq_dec;
	int ret;

	variant = of_device_get_match_data(dev->dev);
	if (!variant)
		return -EINVAL;

	dev->capabilities = variant->capabilities;

	irq_dec = platform_get_irq(dev->pdev, 0);
	if (irq_dec <= 0)
		return irq_dec;
	ret = devm_request_irq(dev->dev, irq_dec, cedrus_irq,
			       0, dev_name(dev->dev), dev);
	if (ret) {
		dev_err(dev->dev, "Failed to request IRQ\n");

		return ret;
	}

	ret = of_reserved_mem_device_init(dev->dev);
	if (ret && ret != -ENODEV) {
		dev_err(dev->dev, "Failed to reserve memory\n");

		return ret;
	}

	ret = cedrus_claim_sram(dev->dev, variant);
	if (ret) {
		dev_err(dev->dev, "Failed to claim SRAM\n");

		goto err_mem;
	}

	dev->ahb_clk = devm_clk_get(dev->dev, "ahb");
	if (IS_ERR(dev->ahb_clk)) {
		dev_err(dev->dev, "Failed to get AHB clock\n");

		ret = PTR_ERR(dev->ahb_clk);
		goto err_sram;
	}

	dev->mod_clk = devm_clk_get(dev->dev, "mod");
	if (IS_ERR(dev->mod_clk)) {
		dev_err(dev->dev, "Failed to get MOD clock\n");

		ret = PTR_ERR(dev->mod_clk);
		goto err_sram;
	}

	dev->ram_clk = devm_clk_get(dev->dev, "ram");
	if (IS_ERR(dev->ram_clk)) {
		dev_err(dev->dev, "Failed to get RAM clock\n");

		ret = PTR_ERR(dev->ram_clk);
		goto err_sram;
	}

	dev->rstc = devm_reset_control_get(dev->dev, NULL);
	if (IS_ERR(dev->rstc)) {
		dev_err(dev->dev, "Failed to get reset control\n");

		ret = PTR_ERR(dev->rstc);
		goto err_sram;
	}

	dev->base = devm_platform_ioremap_resource(dev->pdev, 0);
	if (IS_ERR(dev->base)) {
		dev_err(dev->dev, "Failed to map registers\n");

		ret = PTR_ERR(dev->base);
		goto err_sram;
	}

	ret = clk_set_rate(dev->mod_clk, variant->mod_rate);
	if (ret) {
		dev_err(dev->dev, "Failed to set clock rate\n");

		goto err_sram;
	}

	pm_runtime_enable(dev->dev);
	if (!pm_runtime_enabled(dev->dev)) {
		ret = cedrus_hw_resume(dev->dev);
		if (ret)
			goto err_pm;
	}

	return 0;

err_pm:
	pm_runtime_disable(dev->dev);
err_sram:
	sunxi_sram_release(dev->dev);
err_mem:
	of_reserved_mem_device_release(dev->dev);

	return ret;
}

void cedrus_hw_remove(struct cedrus_dev *dev)
{
	pm_runtime_disable(dev->dev);
	if (!pm_runtime_status_suspended(dev->dev))
		cedrus_hw_suspend(dev->dev);

	sunxi_sram_release(dev->dev);

	of_reserved_mem_device_release(dev->dev);
}
