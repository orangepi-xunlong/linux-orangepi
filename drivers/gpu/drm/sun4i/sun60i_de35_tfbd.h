/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SUN60I_DE35_TFBD_H
#define SUN60I_DE35_TFBD_H

#include <drm/drm_fourcc.h>
#include <linux/align.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/types.h>

/* Relative to the physical channel. No layout selector in DE352 TFBD. */
#define SUN60I_TFBD_BASE	0x5400

struct sun60i_tfbd_regs {
	__le32 ctl, size, crop_xy, crop_size;
	__le32 addr_lo, uv_lo, addr_hi;
	__le32 ovl_size, ovl_xy, fill, bg, reserved, sequence;
};

/*
 * Lossless 32-bit RGB only. Each group of 64 pixels has 8 bytes of
 * metadata immediately before the payload. This does not validate the
 * producer's block ordering or imply that it is safe to offer a modifier.
 */
static inline int sun60i_tfbd_prepare(struct sun60i_tfbd_regs *regs,
				      u32 format, u32 width, u32 height,
				      u32 out_w, u32 out_h, dma_addr_t base,
				      size_t length)
{
	u32 fmt, seq, size, header;
	u64 body;

	if (!width || !height || width > out_w || height > out_h ||
	    out_w > 4096 || out_h > 4096 || !IS_ALIGNED(width, 16) ||
	    !IS_ALIGNED(height, 8) || !IS_ALIGNED(base, 256))
		return -EINVAL;

	switch (format) {
	case DRM_FORMAT_ABGR8888:
	case DRM_FORMAT_ARGB8888:
		fmt = 0x0c;
		seq = format == DRM_FORMAT_ABGR8888 ? 0x0123 : 0x2103;
		break;
	case DRM_FORMAT_ABGR2101010:
	case DRM_FORMAT_ARGB2101010:
		fmt = 0x0e;
		seq = format == DRM_FORMAT_ABGR2101010 ? 0x0123 : 0x2103;
		break;
	default:
		return -EINVAL;
	}

	header = ALIGN(width * height / 8, 256);
	body = (u64)base + header;
	if (length < header + width * height * 4 ||
	    base >= BIT_ULL(40) || body + width * height * 4 > BIT_ULL(40))
		return -ERANGE;

	size = (width - 1) | ((height - 1) << 16);
	*regs = (struct sun60i_tfbd_regs) {
		.ctl = cpu_to_le32(0xff000000 | (fmt << 8) | BIT(2) | BIT(0)),
		.size = cpu_to_le32(size),
		.crop_size = cpu_to_le32(size),
		.addr_lo = cpu_to_le32(lower_32_bits(body)),
		.addr_hi = cpu_to_le32(upper_32_bits(body)),
		.ovl_size = cpu_to_le32((out_w - 1) | ((out_h - 1) << 16)),
		.bg = cpu_to_le32(0xff000000),
		.sequence = cpu_to_le32(seq),
	};
	return 0;
}
#endif
