/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SUN60I_VE2_H
#define SUN60I_VE2_H

#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/interrupt.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fh.h>
#include <media/v4l2-mem2mem.h>

#define VE2_ISP_SIZE 0xa00
#define VE2_ISP_STRIDE0 0xa04
#define VE2_ISP_CTRL 0xa08
#define VE2_ISP_STRIDE1 0xa14
#define VE2_ISP_OUTPUT_SIZE 0xa2c
#define VE2_ISP_Y 0xa78
#define VE2_ISP_U 0xa7c
#define VE2_ISP_V 0xa80
#define VE2_ISP_CLAMP 0xa90
#define VE2_ISP_FILTER 0xa98
#define VE2_ISP_FILTER_MEM 0xa9c
#define VE2_AVC_PARA0 0xb04
#define VE2_AVC_PARA1 0xb08
#define VE2_AVC_PARA2 0xb0c
#define VE2_AVC_TRIG 0xb18
#define VE2_AVC_PUT_BITS 0xb20
#define VE2_AVC_STREAM_START 0xb80
#define VE2_AVC_STREAM_END 0xb84
#define VE2_AVC_STREAM_OFFSET 0xb88
#define VE2_AVC_STREAM_MAX 0xb8c
#define VE2_AVC_STREAM_BITS 0xb90
#define VE2_AVC_REF_Y 0xba0
#define VE2_AVC_REF_C 0xba4
#define VE2_AVC_REC_Y 0xbb0
#define VE2_AVC_REC_C 0xbb4
#define VE2_AVC_REF_SUBPIX 0xbb8
#define VE2_AVC_REC_SUBPIX 0xbbc
#define VE2_AVC_MB_INFO 0xbc0
#define VE2_AVC_LINE 0xbc4
#define VE2_AVC_WRITER_READY BIT(9)
#define VE2_AVC_TRIG_PUT_BITS 1
#define VE2_AVC_TRIG_START 8
#define VE2_RESET_SYNC GENMASK(9, 8)
#define VE2_RESET_ENCODER BIT(24)
#define VE2_MODE_DISABLED 0xc0000007
#define VE2_MODE_ISP BIT(6)
#define VE2_MODE_AVC BIT(7)

#define VE2_IRQ_ENABLE 0xb14
#define VE2_IRQ_STATUS 0xb1c
#define VE2_IRQ_EVENTS GENMASK(3, 0)
#define VE2_IRQ_FINISH BIT(0)
#define VE2_AVC_RESET 0x804
#define VE2_AVC_MODE 0x800
#define VE2_ENCODE_ID 0x8e4
#define VE2_E213_ID 0x21320
#define VE2_ID_MASK GENMASK(19, 0)

struct ve2_dev {
	struct device *dev;
	void __iomem *regs;
	struct reset_control *reset;
	struct clk_bulk_data clocks[5];
	int irq;
	struct completion job_done;
	u32 status;

	struct v4l2_device v4l2;
	struct video_device video;
	struct video_device jpeg_video;
	struct v4l2_m2m_dev *m2m;
	struct mutex lock;
	struct mutex video_lock;
	struct work_struct work;
};

struct ve2_inter {
	void *memory;
	dma_addr_t dma;
	size_t size;
	unsigned int coded_size;
	unsigned int rec_size;
	unsigned int rec_luma;
	unsigned int work_unit;
	unsigned int frame_num;
	unsigned int gop_pos;
	unsigned int idr_id;
	u8 parameter_sets[256];
	unsigned int parameter_size;
};

struct ve2_jpeg {
	void *memory;
	dma_addr_t dma;
	size_t size;
};

struct ve2_rate_control {
	u32 bitrate;
	int target;
	int qp8;
	s64 debt;
};

struct ve2_ctx {
	struct ve2_dev *dev;
	struct v4l2_fh fh;
	struct v4l2_ctrl_handler controls;
	struct mutex drain_lock;
	struct v4l2_ctrl *i_qp;
	struct v4l2_ctrl *p_qp;
	struct v4l2_ctrl *gop;
	struct v4l2_ctrl *bitrate;
	struct v4l2_ctrl *frame_rc;
	struct ve2_rate_control rc;
	struct v4l2_ctrl *avc_level;
	struct v4l2_ctrl *hevc_level;
	struct v4l2_ctrl *hevc_i_qp;
	struct v4l2_ctrl *hevc_p_qp;
	struct v4l2_ctrl *jpeg_quality;
	struct v4l2_pix_format_mplane raw;
	struct v4l2_pix_format_mplane coded;
	struct v4l2_fract timeperframe;
	unsigned int sequence[2];
	unsigned int stream_count;
	bool force_idr;
	bool is_jpeg;
	union {
		struct ve2_inter inter;
		struct ve2_jpeg jpeg;
	};
};

static inline bool ve2_is_uhd(const struct ve2_ctx *ctx)
{
	return ctx->raw.width > 1920 || ctx->raw.height > 1080;
}

static inline void ve2_write(const struct ve2_dev *dev, unsigned int reg, u32 value)
{
	writel(value, dev->regs + reg);
}

static inline u32 ve2_read(const struct ve2_dev *dev, unsigned int reg)
{
	return readl(dev->regs + reg);
}

unsigned int ve2_frame_qp(struct ve2_ctx *ctx, bool idr);
int ve2_h264_start(struct ve2_ctx *ctx);
int ve2_inter_alloc(struct ve2_ctx *ctx, unsigned int units);
void ve2_inter_stop(struct ve2_ctx *ctx);
int ve2_h264_encode(struct ve2_ctx *ctx, struct vb2_v4l2_buffer *src,
		   struct vb2_v4l2_buffer *dst);

void ve2_isp_setup(struct ve2_ctx *ctx, struct vb2_buffer *src,
		   dma_addr_t scratch, u32 format, u32 filter);
void ve2_engine_enable(const struct ve2_dev *dev);
int ve2_engine_run(struct ve2_dev *dev, u32 trigger);
void ve2_engine_stop(const struct ve2_dev *dev);

int ve2_jpeg_start(struct ve2_ctx *ctx);
void ve2_jpeg_stop(struct ve2_ctx *ctx);
int ve2_jpeg_encode(struct ve2_ctx *ctx, struct vb2_v4l2_buffer *src,
		   struct vb2_v4l2_buffer *dst);

int ve2_hevc_start(struct ve2_ctx *ctx);
int ve2_hevc_encode(struct ve2_ctx *ctx, struct vb2_v4l2_buffer *src,
		   struct vb2_v4l2_buffer *dst);

int ve2_v4l2_register(struct ve2_dev *dev);
void ve2_v4l2_unregister(struct ve2_dev *dev);
irqreturn_t ve2_v4l2_irq(struct ve2_dev *dev);

#endif
