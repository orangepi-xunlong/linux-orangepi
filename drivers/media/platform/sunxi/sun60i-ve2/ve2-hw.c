// SPDX-License-Identifier: GPL-2.0-only
#include <linux/sizes.h>
#include <media/videobuf2-dma-contig.h>

#include "sun60i-ve2.h"

void ve2_isp_setup(struct ve2_ctx *ctx, struct vb2_buffer *src,
		   dma_addr_t isp_scratch, u32 format, u32 filter)
{
	struct ve2_dev *dev = ctx->dev;
	const struct v4l2_pix_format_mplane *fmt = &ctx->raw;
	unsigned int w = DIV_ROUND_UP(fmt->width, 8);
	unsigned int h = DIV_ROUND_UP(fmt->height, 8);
	unsigned int stride = fmt->plane_fmt[0].bytesperline;
	unsigned int luma_size = stride * fmt->height;
	dma_addr_t luma = vb2_dma_contig_plane_dma_addr(src, 0);
	dma_addr_t chroma = luma + luma_size;

	ve2_write(dev, VE2_ISP_SIZE, w << 16 | h);
	ve2_write(dev, VE2_ISP_STRIDE0, stride / 16 << 16);
	ve2_write(dev, VE2_ISP_STRIDE1, stride / 16);
	ve2_write(dev, VE2_ISP_OUTPUT_SIZE, h << 16 | w);
	ve2_write(dev, VE2_ISP_CTRL, format);
	ve2_write(dev, VE2_ISP_Y, luma);
	ve2_write(dev, VE2_ISP_U, chroma);
	ve2_write(dev, VE2_ISP_V, chroma + luma_size / 4);
	ve2_write(dev, VE2_ISP_CLAMP, 0x03ff03ff);
	ve2_write(dev, VE2_ISP_FILTER, filter);
	ve2_write(dev, VE2_ISP_FILTER_MEM, isp_scratch);
}

void ve2_engine_stop(const struct ve2_dev *dev)
{
	ve2_write(dev, VE2_IRQ_ENABLE, 0);
	synchronize_irq(dev->irq);
	ve2_write(dev, VE2_AVC_MODE, VE2_MODE_DISABLED | VE2_MODE_AVC);
	ve2_write(dev, VE2_AVC_MODE, VE2_MODE_DISABLED);
	ve2_write(dev, VE2_AVC_RESET, VE2_RESET_ENCODER | VE2_RESET_SYNC);
	ve2_write(dev, VE2_AVC_RESET, VE2_RESET_SYNC);
}

void ve2_engine_enable(const struct ve2_dev *dev)
{
	ve2_write(dev, VE2_AVC_RESET, VE2_RESET_ENCODER | VE2_RESET_SYNC);
	ve2_write(dev, VE2_AVC_RESET, VE2_RESET_SYNC);
	ve2_write(dev, VE2_AVC_MODE, VE2_MODE_DISABLED | VE2_MODE_ISP);
	ve2_write(dev, VE2_AVC_MODE, VE2_MODE_DISABLED | VE2_MODE_ISP | VE2_MODE_AVC);
}

int ve2_engine_run(struct ve2_dev *dev, u32 trigger)
{
	dma_wmb();
	reinit_completion(&dev->job_done);
	ve2_write(dev, VE2_IRQ_ENABLE, VE2_IRQ_EVENTS);
	ve2_write(dev, VE2_AVC_TRIG, trigger);
	if (!wait_for_completion_timeout(&dev->job_done, msecs_to_jiffies(300)))
		return -ETIMEDOUT;
	if ((READ_ONCE(dev->status) & VE2_IRQ_EVENTS) != VE2_IRQ_FINISH)
		return -EIO;

	dma_rmb();
	return 0;
}

int ve2_inter_alloc(struct ve2_ctx *ctx, unsigned int units)
{
	struct ve2_inter *avc = &ctx->inter;
	unsigned int w = ALIGN(ctx->raw.width, 32), h = ALIGN(ctx->raw.height, 64);

	avc->coded_size = ALIGN(ctx->coded.plane_fmt[0].sizeimage, SZ_4K);
	avc->rec_luma = w * (h + 64);
	avc->rec_size = ALIGN(avc->rec_luma * 3 / 2, SZ_4K);
	/*
	 * Keep distinct slots for each subpixel, motion and line buffer.
	 * A UHD frame can contain four times as many blocks as 1080p.
	 */
	avc->work_unit = ve2_is_uhd(ctx) ? SZ_4M : SZ_1M;
	avc->size = avc->coded_size + 2 * avc->rec_size + units * avc->work_unit;
	avc->memory = dma_alloc_coherent(ctx->dev->dev, avc->size, &avc->dma,
					 GFP_KERNEL);
	if (!avc->memory)
		return -ENOMEM;
	avc->frame_num = 0;
	avc->gop_pos = 0;
	avc->idr_id = 0;
	return 0;
}

void ve2_inter_stop(struct ve2_ctx *ctx)
{
	struct ve2_inter *avc = &ctx->inter;

	if (avc->memory)
		dma_free_coherent(ctx->dev->dev, avc->size, avc->memory, avc->dma);
	avc->memory = NULL;
}
