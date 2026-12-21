// SPDX-License-Identifier: GPL-2.0-only
/* Stateful memory-to-memory encoder for the Allwinner A733 VE2. */
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/sizes.h>
#include <media/v4l2-event.h>
#include <media/v4l2-ioctl.h>
#include <media/videobuf2-dma-contig.h>
#include <media/videobuf2-vmalloc.h>

#include "sun60i-ve2.h"

#define VE2_NAME "sun60i-ve2"
#define VE2_MIN_WIDTH 128
#define VE2_MIN_HEIGHT 96
#define VE2_MAX_WIDTH 3840
#define VE2_MAX_HEIGHT 2160
#define VE2_MIN_SRC_BUFFERS 2
#define VE2_MAX_CODED_SIZE (SZ_16M - SZ_4K)

static struct ve2_ctx *ve2_context(struct v4l2_fh *fh)
{
	return container_of(fh, struct ve2_ctx, fh);
}

static int ve2_querycap(struct file *file, void *priv, struct v4l2_capability *cap)
{
	strscpy(cap->driver, VE2_NAME, sizeof(cap->driver));
	strscpy(cap->card, video_devdata(file)->name, sizeof(cap->card));
	return 0;
}

struct ve2_codec {
	u32 fourcc;
	int (*start)(struct ve2_ctx *ctx);
	void (*stop)(struct ve2_ctx *ctx);
	int (*encode)(struct ve2_ctx *ctx, struct vb2_v4l2_buffer *src,
		      struct vb2_v4l2_buffer *dst);
};

static const struct ve2_codec ve2_codecs[] = {
	{ V4L2_PIX_FMT_H264, ve2_h264_start, ve2_inter_stop, ve2_h264_encode },
	{ V4L2_PIX_FMT_HEVC, ve2_hevc_start, ve2_inter_stop, ve2_hevc_encode },
};

static const struct ve2_codec ve2_jpeg_codecs[] = {
	{ V4L2_PIX_FMT_JPEG, ve2_jpeg_start, ve2_jpeg_stop, ve2_jpeg_encode },
	{ V4L2_PIX_FMT_MJPEG, ve2_jpeg_start, ve2_jpeg_stop, ve2_jpeg_encode },
};

static const struct ve2_codec *ve2_codec_at(const struct ve2_ctx *ctx,
					   unsigned int index)
{
	if (ctx->is_jpeg)
		return index < ARRAY_SIZE(ve2_jpeg_codecs) ? &ve2_jpeg_codecs[index] : NULL;
	return index < ARRAY_SIZE(ve2_codecs) ? &ve2_codecs[index] : NULL;
}

static const struct ve2_codec *ve2_find_codec(const struct ve2_ctx *ctx, u32 fourcc)
{
	const struct ve2_codec *codec;
	unsigned int i;

	for (i = 0; (codec = ve2_codec_at(ctx, i)); i++)
		if (codec->fourcc == fourcc)
			return codec;
	return NULL;
}

static const struct ve2_codec *ve2_current_codec(struct ve2_ctx *ctx)
{
	return ve2_find_codec(ctx, ctx->coded.pixelformat);
}

static int ve2_enum_fmt(struct file *file, void *priv, struct v4l2_fmtdesc *f)
{
	struct ve2_ctx *ctx = ve2_context(file_to_v4l2_fh(file));
	const struct ve2_codec *codec;


	if (V4L2_TYPE_IS_OUTPUT(f->type)) {
		if (f->index)
			return -EINVAL;
		f->pixelformat = V4L2_PIX_FMT_NV12;
	} else {
		codec = ve2_codec_at(ctx, f->index);
		if (!codec)
			return -EINVAL;
		f->pixelformat = codec->fourcc;
	}
	return 0;
}

static int ve2_enum_framesizes(struct file *file, void *priv,
			      struct v4l2_frmsizeenum *f)
{
	struct ve2_ctx *ctx = ve2_context(file_to_v4l2_fh(file));

	if (f->index || (f->pixel_format != V4L2_PIX_FMT_NV12 &&
			 !ve2_find_codec(ctx, f->pixel_format)))
		return -EINVAL;
	f->type = V4L2_FRMSIZE_TYPE_STEPWISE;
	f->stepwise.min_width = VE2_MIN_WIDTH;
	f->stepwise.min_height = VE2_MIN_HEIGHT;
	f->stepwise.max_width = VE2_MAX_WIDTH;
	f->stepwise.max_height = VE2_MAX_HEIGHT;
	f->stepwise.step_width = 16;
	f->stepwise.step_height = 2;
	return 0;
}

static void ve2_raw_format(const struct ve2_ctx *ctx,
			   struct v4l2_pix_format_mplane *pix)
{
	struct v4l2_plane_pix_format *plane = &pix->plane_fmt[0];

	pix->width = ALIGN(clamp_t(unsigned int, pix->width, VE2_MIN_WIDTH,
				     VE2_MAX_WIDTH), 16);
	pix->height = ALIGN(clamp_t(unsigned int, pix->height, VE2_MIN_HEIGHT,
				      VE2_MAX_HEIGHT), 2);
	pix->pixelformat = V4L2_PIX_FMT_NV12;
	pix->field = V4L2_FIELD_NONE;
	pix->num_planes = 1;
	if (ctx->is_jpeg) {
		pix->colorspace = V4L2_COLORSPACE_SRGB;
		pix->xfer_func = V4L2_XFER_FUNC_SRGB;
		pix->ycbcr_enc = V4L2_YCBCR_ENC_601;
		pix->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	} else if (!pix->colorspace) {
		pix->colorspace = V4L2_COLORSPACE_REC709;
	}
	plane->bytesperline = pix->width;
	/* The ISP may fetch beyond the last visible line. */
	plane->sizeimage = pix->width * (ALIGN(pix->height, 16) * 3 / 2 + 16);
}

static void ve2_coded_format(const struct ve2_ctx *ctx,
			     struct v4l2_pix_format_mplane *pix)
{
	unsigned int max_size = ctx->is_jpeg ? SZ_16M : VE2_MAX_CODED_SIZE;
	unsigned int min_size = ALIGN(ctx->raw.width * ctx->raw.height * 3 / 2 +
				      SZ_4K, SZ_4K);

	pix->width = ctx->raw.width;
	pix->height = ctx->raw.height;
	if (!ve2_find_codec(ctx, pix->pixelformat))
		pix->pixelformat = ve2_codec_at(ctx, 0)->fourcc;
	pix->field = V4L2_FIELD_NONE;
	pix->num_planes = 1;
	pix->colorspace = ctx->raw.colorspace;
	pix->xfer_func = ctx->raw.xfer_func;
	pix->ycbcr_enc = ctx->raw.ycbcr_enc;
	pix->quantization = ctx->raw.quantization;
	if (ctx->is_jpeg) {
		pix->colorspace = V4L2_COLORSPACE_JPEG;
		pix->xfer_func = V4L2_XFER_FUNC_DEFAULT;
		pix->ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
		pix->quantization = V4L2_QUANTIZATION_DEFAULT;
	}
	pix->plane_fmt[0].bytesperline = 0;
	pix->plane_fmt[0].sizeimage = clamp(pix->plane_fmt[0].sizeimage,
						min_size, max_size);
}

static int ve2_g_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct ve2_ctx *ctx = ve2_context(file_to_v4l2_fh(file));

	f->fmt.pix_mp = V4L2_TYPE_IS_OUTPUT(f->type) ? ctx->raw : ctx->coded;
	return 0;
}

static int ve2_try_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct ve2_ctx *ctx = ve2_context(file_to_v4l2_fh(file));
	struct v4l2_pix_format_mplane *pix = &f->fmt.pix_mp;

	if (V4L2_TYPE_IS_OUTPUT(f->type)) {
		ve2_raw_format(ctx, pix);
	} else {
		/*
		 * A client can negotiate CAPTURE before OUTPUT and reuse the
		 * returned sizeimage in CREATE_BUFS after setting OUTPUT. Use a
		 * valid proposed frame size as an allocation hint only. Coded
		 * dimensions still follow OUTPUT, and smaller buffers are never
		 * accepted by queue_setup.
		 */
		if (pix->width >= VE2_MIN_WIDTH && pix->width <= VE2_MAX_WIDTH &&
		    pix->height >= VE2_MIN_HEIGHT && pix->height <= VE2_MAX_HEIGHT) {
			u32 size = ALIGN(pix->width, 16) * ALIGN(pix->height, 2) * 3 / 2;

			pix->plane_fmt[0].sizeimage = max(pix->plane_fmt[0].sizeimage,
							  ALIGN(size + SZ_4K, SZ_4K));
		}
		ve2_coded_format(ctx, pix);
	}
	return 0;
}

static void ve2_limit_framerate(struct ve2_ctx *ctx)
{
	unsigned int fps = ve2_is_uhd(ctx) ? 30 : 60;

	if (!ctx->is_jpeg &&
	    ctx->timeperframe.denominator > (u64)fps * ctx->timeperframe.numerator)
		ctx->timeperframe = (struct v4l2_fract){ 1, fps };
}

/* The advertised levels must match both the raw geometry and the SPS. */
static void ve2_update_levels(struct ve2_ctx *ctx, bool raw)
{
	bool uhd = ve2_is_uhd(ctx);
	unsigned int avc = uhd ? V4L2_MPEG_VIDEO_H264_LEVEL_5_1 :
				 V4L2_MPEG_VIDEO_H264_LEVEL_4_2;
	unsigned int hevc = uhd ? V4L2_MPEG_VIDEO_HEVC_LEVEL_5 :
				  V4L2_MPEG_VIDEO_HEVC_LEVEL_4_1;
	unsigned int max_rate = 50000000;

	if (ctx->is_jpeg)
		return;

	if (raw) {
		ve2_limit_framerate(ctx);
		v4l2_ctrl_modify_range(ctx->avc_level, avc, avc, 0, avc);
		v4l2_ctrl_modify_range(ctx->hevc_level, hevc, hevc, 0, hevc);
	}

	/* HEVC Main tier bitrate ceilings for levels 4.1 and 5. */
	if (ctx->coded.pixelformat == V4L2_PIX_FMT_HEVC)
		max_rate = uhd ? 25000000 : 20000000;
	v4l2_ctrl_modify_range(ctx->bitrate, 0, max_rate, 1, 0);
}

static int ve2_s_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct ve2_ctx *ctx = ve2_context(file_to_v4l2_fh(file));
	struct v4l2_m2m_ctx *m2m = ctx->fh.m2m_ctx;

	if (ctx->stream_count || vb2_is_busy(v4l2_m2m_get_vq(m2m, f->type)))
		return -EBUSY;
	if (V4L2_TYPE_IS_OUTPUT(f->type) &&
	    vb2_is_busy(v4l2_m2m_get_dst_vq(m2m)))
		return -EBUSY;

	ve2_try_fmt(file, priv, f);
	if (V4L2_TYPE_IS_OUTPUT(f->type)) {
		ctx->raw = f->fmt.pix_mp;
		ve2_coded_format(ctx, &ctx->coded);
	} else {
		ctx->coded = f->fmt.pix_mp;
	}
	ve2_update_levels(ctx, V4L2_TYPE_IS_OUTPUT(f->type));
	return 0;
}

static int ve2_g_parm(struct file *file, void *priv, struct v4l2_streamparm *p)
{
	struct ve2_ctx *ctx = ve2_context(file_to_v4l2_fh(file));

	if (!V4L2_TYPE_IS_OUTPUT(p->type))
		return -EINVAL;
	p->parm.output.capability = V4L2_CAP_TIMEPERFRAME;
	p->parm.output.timeperframe = ctx->timeperframe;
	return 0;
}

static int ve2_s_parm(struct file *file, void *priv, struct v4l2_streamparm *p)
{
	struct ve2_ctx *ctx = ve2_context(file_to_v4l2_fh(file));
	struct v4l2_fract *time = &p->parm.output.timeperframe;

	if (!V4L2_TYPE_IS_OUTPUT(p->type))
		return -EINVAL;
	if (vb2_is_streaming(v4l2_m2m_get_src_vq(ctx->fh.m2m_ctx)) ||
	    vb2_is_streaming(v4l2_m2m_get_dst_vq(ctx->fh.m2m_ctx)))
		return -EBUSY;
	if (time->denominator > U32_MAX / 2 || time->numerator > S32_MAX)
		return -EINVAL;
	if (time->numerator && time->denominator)
		ctx->timeperframe = *time;
	ve2_limit_framerate(ctx);
	return ve2_g_parm(file, priv, p);
}

static int ve2_set_control(struct v4l2_ctrl *ctrl)
{
	struct ve2_ctx *ctx = container_of(ctrl->handler, struct ve2_ctx, controls);

	if (ctrl->id == V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME)
		WRITE_ONCE(ctx->force_idr, true);
	return 0;
}

static const struct v4l2_ctrl_ops ve2_ctrl_ops = {
	.s_ctrl = ve2_set_control,
};

static struct v4l2_pix_format_mplane *ve2_queue_format(struct vb2_queue *q)
{
	struct ve2_ctx *ctx = vb2_get_drv_priv(q);

	return V4L2_TYPE_IS_OUTPUT(q->type) ? &ctx->raw : &ctx->coded;
}

static int ve2_queue_setup(struct vb2_queue *q, unsigned int *num_buffers,
			   unsigned int *num_planes, unsigned int sizes[],
			   struct device *alloc_devs[])
{
	struct ve2_ctx *ctx = vb2_get_drv_priv(q);
	unsigned int size = ve2_queue_format(q)->plane_fmt[0].sizeimage;

	/*
	 * Keep room for the UHD reference frames and motion buffers.
	 * REQBUFS may ask for more raw buffers than the entire CMA pool.
	 * One in flight, one queued and one being filled are sufficient.
	 * Imported DMA-BUFs do not allocate any of this memory here.
	 */
	if (V4L2_TYPE_IS_OUTPUT(q->type) && q->memory == VB2_MEMORY_MMAP &&
	    !ctx->is_jpeg && ve2_is_uhd(ctx) && !*num_planes)
		*num_buffers = min(*num_buffers, 3U);

	if (*num_planes)
		return *num_planes == 1 && sizes[0] >= size ? 0 : -EINVAL;
	*num_planes = 1;
	sizes[0] = size;
	return 0;
}

static int ve2_prepare_buffer(struct vb2_buffer *vb)
{
	struct v4l2_pix_format_mplane *pix = ve2_queue_format(vb->vb2_queue);
	struct vb2_v4l2_buffer *vbuf = to_vb2_v4l2_buffer(vb);

	vbuf->field = V4L2_FIELD_NONE;
	if (vb2_plane_size(vb, 0) < pix->plane_fmt[0].sizeimage)
		return -EINVAL;
	if (V4L2_TYPE_IS_OUTPUT(vb->type)) {
		/* The ISP reads one contiguous NV12 allocation, including padding. */
		if (!IS_ALIGNED(vb2_dma_contig_plane_dma_addr(vb, 0), 16) ||
		    vb->planes[0].data_offset ||
		    vb2_get_plane_payload(vb, 0) < pix->width * pix->height * 3 / 2)
			return -EINVAL;
	} else {
		vb2_set_plane_payload(vb, 0, 0);
	}
	return 0;
}

static void ve2_eos(struct ve2_ctx *ctx)
{
	const struct v4l2_event event = { .type = V4L2_EVENT_EOS };

	v4l2_event_queue_fh(&ctx->fh, &event);
}

static void ve2_queue_buffer(struct vb2_buffer *vb)
{
	struct ve2_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);
	struct v4l2_m2m_ctx *m2m = ctx->fh.m2m_ctx;
	struct vb2_v4l2_buffer *vbuf = to_vb2_v4l2_buffer(vb);

	mutex_lock(&ctx->drain_lock);
	if (!V4L2_TYPE_IS_OUTPUT(vb->type) && v4l2_m2m_dst_buf_is_last(m2m)) {
		vbuf->sequence = ctx->sequence[0]++;
		v4l2_m2m_last_buffer_done(m2m, vbuf);
		ve2_eos(ctx);
	} else {
		v4l2_m2m_buf_queue(m2m, vbuf);
	}
	mutex_unlock(&ctx->drain_lock);
}

static void ve2_return_buffers(struct vb2_queue *q, enum vb2_buffer_state state)
{
	struct ve2_ctx *ctx = vb2_get_drv_priv(q);
	struct v4l2_m2m_ctx *m2m = ctx->fh.m2m_ctx;
	struct vb2_v4l2_buffer *buf;

	while (true) {
		if (V4L2_TYPE_IS_OUTPUT(q->type))
			buf = v4l2_m2m_src_buf_remove(m2m);
		else
			buf = v4l2_m2m_dst_buf_remove(m2m);
		if (!buf)
			return;
		v4l2_m2m_buf_done(buf, state);
	}
}

static int ve2_get_hardware(struct ve2_dev *dev)
{
	int ret;

	mutex_lock(&dev->lock);
	ret = pm_runtime_resume_and_get(dev->dev);
	mutex_unlock(&dev->lock);
	return ret;
}

static void ve2_put_hardware(struct ve2_dev *dev)
{
	mutex_lock(&dev->lock);
	pm_runtime_put_sync_suspend(dev->dev);
	mutex_unlock(&dev->lock);
}

static int ve2_start_streaming(struct vb2_queue *q, unsigned int count)
{
	struct ve2_ctx *ctx = vb2_get_drv_priv(q);
	int ret;

	if (!ctx->stream_count) {
		ret = ve2_get_hardware(ctx->dev);
		if (ret < 0)
			goto return_buffers;
		ctx->rc.bitrate = 0;
		ret = ve2_current_codec(ctx)->start(ctx);
		if (ret)
			goto suspend;
	}
	ctx->stream_count++;
	ctx->sequence[V4L2_TYPE_IS_OUTPUT(q->type)] = 0;
	v4l2_m2m_update_start_streaming_state(ctx->fh.m2m_ctx, q);
	return 0;

suspend:
	ve2_put_hardware(ctx->dev);
return_buffers:
	ve2_return_buffers(q, VB2_BUF_STATE_QUEUED);
	return ret;
}

static void ve2_stop_streaming(struct vb2_queue *q)
{
	struct ve2_ctx *ctx = vb2_get_drv_priv(q);

	v4l2_m2m_update_stop_streaming_state(ctx->fh.m2m_ctx, q);
	ve2_return_buffers(q, VB2_BUF_STATE_ERROR);
	if (--ctx->stream_count == 0) {
		ve2_current_codec(ctx)->stop(ctx);
		ve2_put_hardware(ctx->dev);
	}
}

static const struct vb2_ops ve2_queue_ops = {
	.queue_setup = ve2_queue_setup,
	.buf_prepare = ve2_prepare_buffer,
	.buf_queue = ve2_queue_buffer,
	.start_streaming = ve2_start_streaming,
	.stop_streaming = ve2_stop_streaming,
};

static int ve2_queue_init(void *priv, struct vb2_queue *src, struct vb2_queue *dst)
{
	struct ve2_ctx *ctx = priv;
	int ret;

	src->type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
	src->io_modes = VB2_MMAP | VB2_DMABUF;
	src->drv_priv = ctx;
	src->buf_struct_size = sizeof(struct v4l2_m2m_buffer);
	src->ops = &ve2_queue_ops;
	src->min_queued_buffers = 1;
	src->min_reqbufs_allocation = VE2_MIN_SRC_BUFFERS;
	src->mem_ops = &vb2_dma_contig_memops;
	src->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
	src->lock = &ctx->dev->video_lock;
	src->dev = ctx->dev->dev;
	ret = vb2_queue_init(src);
	if (ret)
		return ret;

	dst->type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	dst->io_modes = VB2_MMAP;
	dst->drv_priv = ctx;
	dst->buf_struct_size = sizeof(struct v4l2_m2m_buffer);
	dst->ops = &ve2_queue_ops;
	dst->min_queued_buffers = 1;
	/*
	 * H.264 and HEVC assemble CAPTURE in software from an internal
	 * DMA bitstream. JPEG DMA writes directly to the CAPTURE plane.
	 */
	dst->mem_ops = ctx->is_jpeg ? &vb2_dma_contig_memops : &vb2_vmalloc_memops;
	dst->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
	dst->lock = &ctx->dev->video_lock;
	dst->dev = ctx->dev->dev;
	return vb2_queue_init(dst);
}

/*
 * VE2 takes a QP per picture. Use the same value for the slice header and
 * hardware. A zero target preserves fixed I/P QP for existing applications.
 */
unsigned int ve2_frame_qp(struct ve2_ctx *ctx, bool idr)
{
	struct ve2_rate_control *rc = &ctx->rc;
	u32 bitrate = READ_ONCE(ctx->bitrate->cur.val);
	struct v4l2_ctrl *ctrl;
	u64 target;
	int qp;

	if (!bitrate || !READ_ONCE(ctx->frame_rc->cur.val)) {
		rc->bitrate = 0;
		if (ctx->coded.pixelformat == V4L2_PIX_FMT_HEVC)
			ctrl = idr ? ctx->hevc_i_qp : ctx->hevc_p_qp;
		else
			ctrl = idr ? ctx->i_qp : ctx->p_qp;
		return READ_ONCE(ctrl->cur.val);
	}

	if (rc->bitrate != bitrate) {
		target = div_u64((u64)bitrate * ctx->timeperframe.numerator,
				 ctx->timeperframe.denominator);
		rc->target = clamp_t(u64, target, 1, VE2_MAX_CODED_SIZE * 8);
		rc->bitrate = bitrate;
		rc->debt = 0;
		/* Start from the available bits per pixel before feedback. */
		qp = 30 + 5 * (ilog2(ctx->raw.width * ctx->raw.height) -
			       ilog2(rc->target) - 2);
		if (ctx->coded.pixelformat == V4L2_PIX_FMT_HEVC)
			qp -= 4;
		rc->qp8 = clamp(qp, 15, 48) * 8;
	}

	return DIV_ROUND_CLOSEST(rc->qp8, 8);
}

/*
 * Account for the complete access unit including parameter sets. Spread
 * bursts over subsequent pictures and bound both the history and slew.
 * Keep QP in eighths to avoid rounding away small persistent errors.
 */
static void ve2_update_rate(struct ve2_ctx *ctx, struct vb2_v4l2_buffer *dst)
{
	struct ve2_rate_control *rc = &ctx->rc;
	int bits = vb2_get_plane_payload(&dst->vb2_buf, 0) * 8;
	s64 limit = 36LL * rc->target;
	int budget, delta;

	if (!rc->bitrate)
		return;

	budget = rc->target - clamp(div_s64(rc->debt, 16),
				    -rc->target * 3 / 4, rc->target * 3 / 4);
	rc->debt = clamp(rc->debt + bits - rc->target, -limit, limit);
	if ((dst->flags & V4L2_BUF_FLAG_KEYFRAME) && READ_ONCE(ctx->gop->cur.val) > 1)
		return;

	delta = div_s64(16LL * (bits - budget), max(bits, budget));
	rc->qp8 = clamp(rc->qp8 + delta, 0, 51 * 8);
}

static void ve2_process(struct work_struct *work)
{
	struct ve2_dev *dev = container_of(work, struct ve2_dev, work);
	struct ve2_ctx *ctx = v4l2_m2m_get_curr_priv(dev->m2m);
	struct vb2_v4l2_buffer *src, *dst;
	int ret;

	src = v4l2_m2m_next_src_buf(ctx->fh.m2m_ctx);
	dst = v4l2_m2m_next_dst_buf(ctx->fh.m2m_ctx);
	src->sequence = ctx->sequence[1]++;
	dst->sequence = ctx->sequence[0]++;
	v4l2_m2m_buf_copy_metadata(src, dst);
	ret = ve2_current_codec(ctx)->encode(ctx, src, dst);
	if (!ret && !ctx->is_jpeg)
		ve2_update_rate(ctx, dst);
	mutex_lock(&ctx->drain_lock);
	if (v4l2_m2m_is_last_draining_src_buf(ctx->fh.m2m_ctx, src)) {
		dst->flags |= V4L2_BUF_FLAG_LAST;
		v4l2_m2m_mark_stopped(ctx->fh.m2m_ctx);
		ve2_eos(ctx);
	}
	v4l2_m2m_buf_done_and_job_finish(dev->m2m, ctx->fh.m2m_ctx,
				ret ? VB2_BUF_STATE_ERROR : VB2_BUF_STATE_DONE);
	mutex_unlock(&ctx->drain_lock);
}

static void ve2_device_run(void *priv)
{
	struct ve2_ctx *ctx = priv;

	schedule_work(&ctx->dev->work);
}

static const struct v4l2_m2m_ops ve2_m2m_ops = {
	.device_run = ve2_device_run,
};

/* Advertise both supported levels before the application sets OUTPUT. */
static struct v4l2_ctrl *ve2_menu(struct v4l2_ctrl_handler *hdl, u32 id,
				  u32 min, u32 max)
{
	const struct v4l2_ctrl_config config = {
		.id = id,
		.min = min,
		.max = max,
		.def = min,
		.menu_skip_mask = id == V4L2_CID_MPEG_VIDEO_H264_LEVEL ?
				  BIT(V4L2_MPEG_VIDEO_H264_LEVEL_5_0) : 0,
	};

	return v4l2_ctrl_new_custom(hdl, &config, NULL);
}

static void ve2_fixed_menu(struct v4l2_ctrl_handler *hdl, u32 id, u32 value)
{
	ve2_menu(hdl, id, value, value);
}

static void ve2_video_controls(struct ve2_ctx *ctx)
{
	struct v4l2_ctrl_handler *ctrl = &ctx->controls;

	ctx->i_qp = v4l2_ctrl_new_std(ctrl, NULL, V4L2_CID_MPEG_VIDEO_H264_I_FRAME_QP,
				      0, 51, 1, 30);
	ctx->p_qp = v4l2_ctrl_new_std(ctrl, NULL, V4L2_CID_MPEG_VIDEO_H264_P_FRAME_QP,
				      0, 51, 1, 30);
	ctx->bitrate = v4l2_ctrl_new_std(ctrl, NULL, V4L2_CID_MPEG_VIDEO_BITRATE,
					 0, 50000000, 1, 0);
	ctx->frame_rc = v4l2_ctrl_new_std(ctrl, NULL, V4L2_CID_MPEG_VIDEO_FRAME_RC_ENABLE,
					  0, 1, 1, 1);
	ve2_fixed_menu(ctrl, V4L2_CID_MPEG_VIDEO_BITRATE_MODE,
		       V4L2_MPEG_VIDEO_BITRATE_MODE_VBR);
	ctx->gop = v4l2_ctrl_new_std(ctrl, NULL, V4L2_CID_MPEG_VIDEO_GOP_SIZE,
				     1, 120, 1, 30);
	v4l2_ctrl_new_std(ctrl, &ve2_ctrl_ops,
					   V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME,
					   0, 0, 0, 0);
	v4l2_ctrl_new_std(ctrl, NULL, V4L2_CID_MIN_BUFFERS_FOR_OUTPUT,
			  VE2_MIN_SRC_BUFFERS, VE2_MIN_SRC_BUFFERS, 1,
			  VE2_MIN_SRC_BUFFERS);
	v4l2_ctrl_new_std(ctrl, NULL, V4L2_CID_MPEG_VIDEO_B_FRAMES, 0, 0, 1, 0);
	ve2_fixed_menu(ctrl, V4L2_CID_MPEG_VIDEO_H264_PROFILE,
		       V4L2_MPEG_VIDEO_H264_PROFILE_HIGH);
	ctx->avc_level = ve2_menu(ctrl, V4L2_CID_MPEG_VIDEO_H264_LEVEL,
				  V4L2_MPEG_VIDEO_H264_LEVEL_4_2,
				  V4L2_MPEG_VIDEO_H264_LEVEL_5_1);
	ctx->hevc_i_qp = v4l2_ctrl_new_std(ctrl, NULL, V4L2_CID_MPEG_VIDEO_HEVC_I_FRAME_QP,
					   0, 51, 1, 30);
	ctx->hevc_p_qp = v4l2_ctrl_new_std(ctrl, NULL, V4L2_CID_MPEG_VIDEO_HEVC_P_FRAME_QP,
					   0, 51, 1, 30);
	ve2_fixed_menu(ctrl, V4L2_CID_MPEG_VIDEO_HEVC_PROFILE,
		       V4L2_MPEG_VIDEO_HEVC_PROFILE_MAIN);
	ctx->hevc_level = ve2_menu(ctrl, V4L2_CID_MPEG_VIDEO_HEVC_LEVEL,
				   V4L2_MPEG_VIDEO_HEVC_LEVEL_4_1,
				   V4L2_MPEG_VIDEO_HEVC_LEVEL_5);
}

static int ve2_open(struct file *file)
{
	struct ve2_dev *dev = video_drvdata(file);
	struct ve2_ctx *ctx;
	struct v4l2_ctrl_handler *ctrl;
	int ret;

	ctx = kzalloc_obj(*ctx);
	if (!ctx)
		return -ENOMEM;
	ctx->dev = dev;
	ctx->is_jpeg = video_devdata(file) == &dev->jpeg_video;
	mutex_init(&ctx->drain_lock);
	v4l2_fh_init(&ctx->fh, video_devdata(file));
	ctx->raw.width = 640;
	ctx->raw.height = 480;
	ctx->timeperframe.numerator = 1;
	ctx->timeperframe.denominator = 30;
	ve2_raw_format(ctx, &ctx->raw);
	ve2_coded_format(ctx, &ctx->coded);
	ctrl = &ctx->controls;
	v4l2_ctrl_handler_init(ctrl, ctx->is_jpeg ? 1 : 17);
	if (ctx->is_jpeg)
		ctx->jpeg_quality = v4l2_ctrl_new_std(ctrl, NULL,
						    V4L2_CID_JPEG_COMPRESSION_QUALITY,
						    1, 100, 1, 90);
	else
		ve2_video_controls(ctx);
	if (ctrl->error) {
		ret = ctrl->error;
		goto exit_fh;
	}
	ctx->fh.ctrl_handler = ctrl;
	ctx->fh.m2m_ctx = v4l2_m2m_ctx_init(dev->m2m, ctx, ve2_queue_init);
	if (IS_ERR(ctx->fh.m2m_ctx)) {
		ret = PTR_ERR(ctx->fh.m2m_ctx);
		goto exit_fh;
	}
	v4l2_fh_add(&ctx->fh, file);
	return 0;

exit_fh:
	v4l2_ctrl_handler_free(ctrl);
	v4l2_fh_exit(&ctx->fh);
	kfree(ctx);
	return ret;
}

static int ve2_close(struct file *file)
{
	struct ve2_ctx *ctx = ve2_context(file_to_v4l2_fh(file));

	mutex_lock(&ctx->dev->video_lock);
	v4l2_m2m_ctx_release(ctx->fh.m2m_ctx);
	/* The final job can still be releasing the drain lock. */
	mutex_lock(&ctx->drain_lock);
	mutex_unlock(&ctx->drain_lock);
	mutex_unlock(&ctx->dev->video_lock);
	v4l2_ctrl_handler_free(&ctx->controls);
	v4l2_fh_del(&ctx->fh, file);
	v4l2_fh_exit(&ctx->fh);
	kfree(ctx);
	return 0;
}

static int ve2_encoder_cmd(struct file *file, void *priv,
			   struct v4l2_encoder_cmd *cmd)
{
	struct ve2_ctx *ctx = ve2_context(file_to_v4l2_fh(file));
	struct v4l2_m2m_ctx *m2m = ctx->fh.m2m_ctx;
	int ret;

	ret = v4l2_m2m_ioctl_try_encoder_cmd(file, priv, cmd);
	if (ret)
		return ret;
	if (!vb2_is_streaming(v4l2_m2m_get_src_vq(m2m)) ||
	    !vb2_is_streaming(v4l2_m2m_get_dst_vq(m2m)))
		return 0;
	mutex_lock(&ctx->drain_lock);
	ret = v4l2_m2m_ioctl_encoder_cmd(file, priv, cmd);
	if (ret)
		goto unlock;
	if (cmd->cmd == V4L2_ENC_CMD_STOP && v4l2_m2m_has_stopped(m2m))
		ve2_eos(ctx);
	if (cmd->cmd == V4L2_ENC_CMD_START) {
		vb2_clear_last_buffer_dequeued(v4l2_m2m_get_dst_vq(m2m));
		WRITE_ONCE(ctx->force_idr, true);
	}

unlock:
	mutex_unlock(&ctx->drain_lock);
	return ret;
}

static int ve2_subscribe_event(struct v4l2_fh *fh,
			       const struct v4l2_event_subscription *sub)
{
	if (sub->type == V4L2_EVENT_EOS)
		return v4l2_event_subscribe(fh, sub, 0, NULL);
	return v4l2_ctrl_subscribe_event(fh, sub);
}

static const struct v4l2_ioctl_ops ve2_ioctl_ops = {
	.vidioc_querycap = ve2_querycap,
	.vidioc_enum_fmt_vid_out = ve2_enum_fmt,
	.vidioc_enum_fmt_vid_cap = ve2_enum_fmt,
	.vidioc_enum_framesizes = ve2_enum_framesizes,
	.vidioc_try_fmt_vid_out_mplane = ve2_try_fmt,
	.vidioc_try_fmt_vid_cap_mplane = ve2_try_fmt,
	.vidioc_g_fmt_vid_out_mplane = ve2_g_fmt,
	.vidioc_g_fmt_vid_cap_mplane = ve2_g_fmt,
	.vidioc_s_fmt_vid_out_mplane = ve2_s_fmt,
	.vidioc_s_fmt_vid_cap_mplane = ve2_s_fmt,
	.vidioc_g_parm = ve2_g_parm,
	.vidioc_s_parm = ve2_s_parm,
	.vidioc_reqbufs = v4l2_m2m_ioctl_reqbufs,
	.vidioc_querybuf = v4l2_m2m_ioctl_querybuf,
	.vidioc_qbuf = v4l2_m2m_ioctl_qbuf,
	.vidioc_dqbuf = v4l2_m2m_ioctl_dqbuf,
	.vidioc_create_bufs = v4l2_m2m_ioctl_create_bufs,
	.vidioc_prepare_buf = v4l2_m2m_ioctl_prepare_buf,
	.vidioc_expbuf = v4l2_m2m_ioctl_expbuf,
	.vidioc_streamon = v4l2_m2m_ioctl_streamon,
	.vidioc_streamoff = v4l2_m2m_ioctl_streamoff,
	.vidioc_try_encoder_cmd = v4l2_m2m_ioctl_try_encoder_cmd,
	.vidioc_encoder_cmd = ve2_encoder_cmd,
	.vidioc_subscribe_event = ve2_subscribe_event,
	.vidioc_unsubscribe_event = v4l2_event_unsubscribe,
};

static const struct v4l2_file_operations ve2_fops = {
	.owner = THIS_MODULE,
	.open = ve2_open,
	.release = ve2_close,
	.poll = v4l2_m2m_fop_poll,
	.mmap = v4l2_m2m_fop_mmap,
	.unlocked_ioctl = video_ioctl2,
};

irqreturn_t ve2_v4l2_irq(struct ve2_dev *dev)
{
	u32 status = ve2_read(dev, VE2_IRQ_STATUS) & VE2_IRQ_EVENTS;

	if (!status)
		return IRQ_NONE;
	ve2_write(dev, VE2_IRQ_ENABLE, 0);
	ve2_write(dev, VE2_IRQ_STATUS, status);
	WRITE_ONCE(dev->status, status);
	complete(&dev->job_done);
	return IRQ_HANDLED;
}

static int ve2_register_node(struct ve2_dev *dev, struct video_device *video,
			    const char *name)
{
	video->v4l2_dev = &dev->v4l2;
	video->fops = &ve2_fops;
	video->ioctl_ops = &ve2_ioctl_ops;
	video->vfl_dir = VFL_DIR_M2M;
	video->device_caps = V4L2_CAP_VIDEO_M2M_MPLANE | V4L2_CAP_STREAMING;
	video->lock = &dev->video_lock;
	video->release = video_device_release_empty;
	strscpy(video->name, name);
	video_set_drvdata(video, dev);
	if (video == &dev->jpeg_video) {
		v4l2_disable_ioctl(video, VIDIOC_G_PARM);
		v4l2_disable_ioctl(video, VIDIOC_S_PARM);
	}
	return video_register_device(video, VFL_TYPE_VIDEO, -1);
}

int ve2_v4l2_register(struct ve2_dev *dev)
{
	struct device *device = dev->dev;
	int ret;

	mutex_init(&dev->video_lock);
	init_completion(&dev->job_done);
	INIT_WORK(&dev->work, ve2_process);
	ret = v4l2_device_register(device, &dev->v4l2);
	if (ret)
		return ret;
	dev->m2m = v4l2_m2m_init(&ve2_m2m_ops);
	if (IS_ERR(dev->m2m)) {
		ret = PTR_ERR(dev->m2m);
		goto unregister;
	}
	ret = ve2_register_node(dev, &dev->video, "Allwinner A733 VE2 Encoder");
	if (ret)
		goto release;
	ret = ve2_register_node(dev, &dev->jpeg_video, "Allwinner A733 VE2 JPEG Encoder");
	if (ret)
		goto unregister_video;
	return 0;

unregister_video:
	video_unregister_device(&dev->video);
release:
	v4l2_m2m_release(dev->m2m);
unregister:
	v4l2_device_unregister(&dev->v4l2);
	return ret;
}

void ve2_v4l2_unregister(struct ve2_dev *dev)
{
	video_unregister_device(&dev->jpeg_video);
	video_unregister_device(&dev->video);
	cancel_work_sync(&dev->work);
	v4l2_m2m_release(dev->m2m);
	v4l2_device_unregister(&dev->v4l2);
}
