// SPDX-License-Identifier: GPL-2.0-only
/*
 * Allwinner E213 baseline JPEG and MJPEG.
 * JPEG header and table generation adapted from the Cedrus JPEG encoder
 * by Arun Iyengar.
 */
#include <linux/sizes.h>
#include <media/v4l2-jpeg.h>
#include <media/videobuf2-dma-contig.h>

#include "sun60i-ve2.h"

#define VE2_JPEG_MODE		BIT(16)
#define VE2_JPEG_QUANT_INDEX	0xbe0
#define VE2_JPEG_QUANT_DATA	0xbe4
#define VE2_JPEG_FILL		BIT(31)
#define VE2_JPEG_STUFF		BIT(30)
#define VE2_JPEG_HEADER_SIZE	1024

struct ve2_jpeg_header {
	u8 data[VE2_JPEG_HEADER_SIZE];
	u8 qt[2][V4L2_JPEG_PIXELS_IN_BLOCK];
	unsigned int length;
};

struct ve2_jpeg_writer {
	u8 *buf;
	unsigned int pos;
};

static void ve2_jpeg_put8(struct ve2_jpeg_writer *w, u8 value)
{
	w->buf[w->pos++] = value;
}

static void ve2_jpeg_put16(struct ve2_jpeg_writer *w, u16 value)
{
	ve2_jpeg_put8(w, value >> 8);
	ve2_jpeg_put8(w, value & 0xff);
}

static void ve2_jpeg_put(struct ve2_jpeg_writer *w,
				const u8 *data, unsigned int size)
{
	memcpy(w->buf + w->pos, data, size);
	w->pos += size;
}

#define JPEG_MARKER_SOI		0xffd8
#define JPEG_MARKER_EOI		0xffd9
#define JPEG_MARKER_APP0	0xffe0
#define JPEG_MARKER_DQT		0xffdb
#define JPEG_MARKER_SOF0	0xffc0
#define JPEG_MARKER_DHT		0xffc4
#define JPEG_MARKER_COM		0xfffe
#define JPEG_MARKER_SOS		0xffda

/* The smallest comment segment: the marker and its length field. */
#define JPEG_COM_MIN_SIZE	4

/* The quality scaling of the IJG library, on the Annex K tables. */
static void ve2_jpeg_scale_tables(struct ve2_jpeg_header *jpeg_ctx,
					 int quality)
{
	static const u8 * const ref[2] = {
		v4l2_jpeg_ref_table_luma_qt,
		v4l2_jpeg_ref_table_chroma_qt,
	};
	unsigned int scale, t, i, value;

	quality = clamp(quality, 1, 100);
	scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;

	for (t = 0; t < 2; t++) {
		for (i = 0; i < V4L2_JPEG_PIXELS_IN_BLOCK; i++) {
			value = (ref[t][i] * scale + 50) / 100;
			jpeg_ctx->qt[t][i] = clamp(value, 1U, 255U);
		}
	}

}

/*
 * SOI, JFIF APP0, DQT, SOF0 (three components, 4:2:0), DHT (the Annex K
 * tables), a comment segment that pads the headers to a multiple of 1024
 * bytes, SOS. The scan follows at the next 1024-byte boundary of the coded
 * buffer, where the engine starts writing.
 */
static void ve2_jpeg_build_header(struct ve2_jpeg_header *jpeg_ctx,
					 unsigned int width,
					 unsigned int height)
{
	static const u8 jfif[] = {
		'J', 'F', 'I', 'F', 0,
		1, 1,		/* version 1.01 */
		0,		/* aspect ratio only */
		0, 1, 0, 1,	/* 1:1 */
		0, 0,		/* no thumbnail */
	};
	static const struct {
		u8		class_id;
		const u8	*table;
		unsigned int	size;
	} dht[] = {
		{ V4L2_JPEG_DC_HT | V4L2_JPEG_LUM_HT,
		  v4l2_jpeg_ref_table_luma_dc_ht, V4L2_JPEG_REF_HT_DC_LEN },
		{ V4L2_JPEG_AC_HT | V4L2_JPEG_LUM_HT,
		  v4l2_jpeg_ref_table_luma_ac_ht, V4L2_JPEG_REF_HT_AC_LEN },
		{ V4L2_JPEG_DC_HT | V4L2_JPEG_CHR_HT,
		  v4l2_jpeg_ref_table_chroma_dc_ht, V4L2_JPEG_REF_HT_DC_LEN },
		{ V4L2_JPEG_AC_HT | V4L2_JPEG_CHR_HT,
		  v4l2_jpeg_ref_table_chroma_ac_ht, V4L2_JPEG_REF_HT_AC_LEN },
	};
	struct ve2_jpeg_writer w = { .buf = jpeg_ctx->data };
	const unsigned int sos_size = 2 + 12;
	unsigned int i, t, length, com_size;

	ve2_jpeg_put16(&w, JPEG_MARKER_SOI);

	ve2_jpeg_put16(&w, JPEG_MARKER_APP0);
	ve2_jpeg_put16(&w, 2 + sizeof(jfif));
	ve2_jpeg_put(&w, jfif, sizeof(jfif));

	/* The tables go in zigzag order, 8-bit precision. */
	ve2_jpeg_put16(&w, JPEG_MARKER_DQT);
	ve2_jpeg_put16(&w, 2 + 2 * (1 + V4L2_JPEG_PIXELS_IN_BLOCK));
	for (t = 0; t < 2; t++) {
		ve2_jpeg_put8(&w, t);
		for (i = 0; i < V4L2_JPEG_PIXELS_IN_BLOCK; i++)
			ve2_jpeg_put8(&w, jpeg_ctx->qt[t][v4l2_jpeg_zigzag_scan_index[i]]);
	}

	ve2_jpeg_put16(&w, JPEG_MARKER_SOF0);
	ve2_jpeg_put16(&w, 2 + 6 + 3 * 3);
	ve2_jpeg_put8(&w, 8);
	ve2_jpeg_put16(&w, height);
	ve2_jpeg_put16(&w, width);
	ve2_jpeg_put8(&w, 3);
	/* Y: 2x2 sampling, table 0; Cb and Cr: 1x1, table 1. */
	ve2_jpeg_put8(&w, 1);
	ve2_jpeg_put8(&w, 0x22);
	ve2_jpeg_put8(&w, 0);
	for (i = 2; i <= 3; i++) {
		ve2_jpeg_put8(&w, i);
		ve2_jpeg_put8(&w, 0x11);
		ve2_jpeg_put8(&w, 1);
	}

	length = 2;
	for (t = 0; t < ARRAY_SIZE(dht); t++)
		length += 1 + dht[t].size;
	ve2_jpeg_put16(&w, JPEG_MARKER_DHT);
	ve2_jpeg_put16(&w, length);
	for (t = 0; t < ARRAY_SIZE(dht); t++) {
		ve2_jpeg_put8(&w, dht[t].class_id);
		ve2_jpeg_put(&w, dht[t].table, dht[t].size);
	}

	com_size = ALIGN(w.pos + sos_size + JPEG_COM_MIN_SIZE,
			 VE2_JPEG_HEADER_SIZE) - w.pos - sos_size;
	ve2_jpeg_put16(&w, JPEG_MARKER_COM);
	ve2_jpeg_put16(&w, com_size - 2);
	/* Keep alignment padding valid text for JPEG comment parsers. */
	memset(w.buf + w.pos, ' ', com_size - 4);
	w.pos += com_size - 4;

	ve2_jpeg_put16(&w, JPEG_MARKER_SOS);
	ve2_jpeg_put16(&w, sos_size - 2);
	ve2_jpeg_put8(&w, 3);
	ve2_jpeg_put8(&w, 1);
	ve2_jpeg_put8(&w, 0x00);
	for (i = 2; i <= 3; i++) {
		ve2_jpeg_put8(&w, i);
		ve2_jpeg_put8(&w, 0x11);
	}
	ve2_jpeg_put8(&w, 0);	/* Ss */
	ve2_jpeg_put8(&w, 63);	/* Se */
	ve2_jpeg_put8(&w, 0);	/* Ah, Al */

	jpeg_ctx->length = w.pos;
}

/* Formats */


int ve2_jpeg_start(struct ve2_ctx *ctx)
{
	struct ve2_jpeg *jpeg = &ctx->jpeg;

	/* This revision uses a separate coherent area for ISP filter lines. */
	jpeg->size = ve2_is_uhd(ctx) ? SZ_2M : SZ_1M;
	jpeg->memory = dma_alloc_coherent(ctx->dev->dev, jpeg->size,
					 &jpeg->dma, GFP_KERNEL);
	return jpeg->memory ? 0 : -ENOMEM;
}

void ve2_jpeg_stop(struct ve2_ctx *ctx)
{
	struct ve2_jpeg *jpeg = &ctx->jpeg;

	dma_free_coherent(ctx->dev->dev, jpeg->size, jpeg->memory, jpeg->dma);
	jpeg->memory = NULL;
}

int ve2_jpeg_encode(struct ve2_ctx *ctx, struct vb2_v4l2_buffer *src,
		   struct vb2_v4l2_buffer *dst)
{
	struct ve2_dev *dev = ctx->dev;
	struct vb2_buffer *vb = &dst->vb2_buf;
	struct ve2_jpeg_header header;
	dma_addr_t dma = vb2_dma_contig_plane_dma_addr(vb, 0);
	unsigned int capacity = vb2_plane_size(vb, 0);
	unsigned int length, filter, table, i;
	u8 *output = vb2_plane_vaddr(vb, 0);
	int ret;

	if (!output)
		return -EINVAL;
	ve2_jpeg_scale_tables(&header, READ_ONCE(ctx->jpeg_quality->cur.val));
	ve2_jpeg_build_header(&header, ctx->raw.width, ctx->raw.height);
	memcpy(output, header.data, header.length);
	filter = ctx->raw.width > 512 ? 0x00600000 : 0x00200000;

	ve2_engine_enable(dev);
	ve2_isp_setup(ctx, &src->vb2_buf, ctx->jpeg.dma, 0x00020021, filter);
	ve2_write(dev, VE2_AVC_TRIG, VE2_JPEG_MODE);
	ve2_write(dev, VE2_IRQ_STATUS, VE2_IRQ_EVENTS);
	ve2_write(dev, VE2_AVC_STREAM_OFFSET, 0);
	ve2_write(dev, VE2_AVC_STREAM_START, dma >> 8);
	ve2_write(dev, VE2_AVC_STREAM_END, (dma + capacity - 1) >> 8);
	ve2_write(dev, VE2_AVC_STREAM_MAX, (capacity - 2) * 8);
	ve2_write(dev, VE2_AVC_PARA0, VE2_JPEG_FILL | VE2_JPEG_STUFF |
		  (1024 / header.qt[1][0]) << 16 | 1024 / header.qt[0][0]);
	ve2_write(dev, VE2_AVC_PARA1, GENMASK(31, 30));
	ve2_write(dev, VE2_JPEG_QUANT_INDEX, 0);
	for (table = 0; table < ARRAY_SIZE(header.qt); table++) {
		for (i = 0; i < V4L2_JPEG_PIXELS_IN_BLOCK; i++) {
			unsigned int q = header.qt[table][i];
			unsigned int reciprocal = min(65536 / q + 1, 65535U);

			ve2_write(dev, VE2_JPEG_QUANT_DATA,
				  DIV_ROUND_UP(q, 2) << 16 | reciprocal);
		}
	}
	ve2_write(dev, VE2_AVC_STREAM_OFFSET, header.length * 8);
	ve2_write(dev, VE2_AVC_STREAM_START, dma >> 8);
	ve2_write(dev, VE2_AVC_STREAM_END, (dma + capacity - 1) >> 8);
	ve2_write(dev, VE2_AVC_STREAM_MAX, (capacity - 2) * 8);
	ret = ve2_engine_run(dev, VE2_JPEG_MODE | VE2_AVC_TRIG_START);
	length = DIV_ROUND_UP(ve2_read(dev, VE2_AVC_STREAM_BITS), 8);
	ve2_engine_stop(dev);
	if (ret)
		return ret;
	if (length <= header.length || length > capacity - 2)
		return -EIO;

	if (output[length - 2] != 0xff || output[length - 1] != 0xd9) {
		output[length++] = 0xff;
		output[length++] = 0xd9;
	}
	vb2_set_plane_payload(vb, 0, length);
	dst->flags |= V4L2_BUF_FLAG_KEYFRAME;
	return 0;
}
