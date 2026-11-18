// SPDX-License-Identifier: (GPL-2.0-or-later OR MIT)
/*
 * RK3576 H.264 decoder power-up sequence.
 *
 * The priming task and register values come from the Rockchip BSP's
 * mpp_hack_rk3576.c, Copyright (c) 2024 Rockchip Electronics Co., Ltd.
 * The task initializes the deblocking state after the decoder loses power.
 */

#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>

#include "rkvdec.h"
#include "rkvdec-vdpu383-regs.h"

#define VDPU383_PRIME_LINK_CTRL		0x00
#define VDPU383_PRIME_LINK_ADDR		0x04
#define VDPU383_PRIME_LINK_MODE		0x08
#define VDPU383_PRIME_LINK_COMMIT	0x0c
#define VDPU383_PRIME_LINK_ENABLE	0x18
#define VDPU383_PRIME_IRQ_DISABLE	BIT(15)

#define VDPU383_PRIME_RLC		0x000
#define VDPU383_PRIME_PPS		0x040
#define VDPU383_PRIME_RPS		0x140
#define VDPU383_PRIME_STREAM_RCB		0x240
#define VDPU383_PRIME_INTRA_RCB		0x340
#define VDPU383_PRIME_OUTPUT		0x540
#define VDPU383_PRIME_COLMV		0xb40
#define VDPU383_PRIME_NODE		0x1000
#define VDPU383_PRIME_REGS0		(VDPU383_PRIME_NODE + 0x020)
#define VDPU383_PRIME_REGS1		(VDPU383_PRIME_NODE + 0x100)
#define VDPU383_PRIME_REGS2		(VDPU383_PRIME_NODE + 0x200)
#define VDPU383_PRIME_DEBUG		(VDPU383_PRIME_NODE + 0x400)
#define VDPU383_PRIME_BUF_SIZE		0x2000

static const u8 vdpu383_prime_rlc[] = {
	0x00, 0x00, 0x01, 0x65, 0x88, 0x82, 0x0b, 0x01,
	0x2f, 0x08, 0xc5, 0x00, 0x01, 0x51, 0x78, 0xe0,
	0x00, 0x24, 0xf7, 0x1c, 0x00, 0x04, 0xcc, 0xeb,
	0x89, 0xd7, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const u8 vdpu383_prime_pps[] = {
	0x40, 0x26, 0x00, 0x10, 0x04, 0x08, 0x00, 0x08,
	0x80, 0x01, 0x00, 0x00, 0x00, 0x40, 0x01, 0xd8,
	0x07, 0x7c, 0x7a, 0x00, 0x00, 0x00, 0x00, 0x04,
};

int rkvdec_vdpu383_alloc_priming_buffer(struct rkvdec_dev *rkvdec)
{
	__le32 *regs;
	u8 *buf;
	u32 dma;

	buf = dmam_alloc_coherent(rkvdec->dev, VDPU383_PRIME_BUF_SIZE,
				  &rkvdec->h264_priming_dma, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	dma = lower_32_bits(rkvdec->h264_priming_dma);
	memcpy(buf + VDPU383_PRIME_RLC, vdpu383_prime_rlc, sizeof(vdpu383_prime_rlc));
	memcpy(buf + VDPU383_PRIME_PPS, vdpu383_prime_pps, sizeof(vdpu383_prime_pps));

	regs = (__le32 *)(buf + VDPU383_PRIME_NODE);
	regs[8] = cpu_to_le32(VDPU383_MODE_H264);
	regs[13] = cpu_to_le32(0xffff);		/* core timeout */
	regs[16] = cpu_to_le32(0x101);		/* error processing */
	regs[20] = cpu_to_le32(0xffffffff);	/* CABAC error mask */
	regs[21] = cpu_to_le32(0x3ff3ffff);

	regs[64] = cpu_to_le32(0x76543210);	/* priming task marker */
	regs[66] = cpu_to_le32(sizeof(vdpu383_prime_rlc));
	regs[67] = cpu_to_le32(0xa8);		/* global parameters */
	regs[68] = cpu_to_le32(2);		/* luma stride */
	regs[69] = cpu_to_le32(2);		/* chroma stride */
	regs[70] = cpu_to_le32(0x40);		/* luma plane size */

	regs[128] = cpu_to_le32(dma + VDPU383_PRIME_RLC);
	regs[129] = cpu_to_le32(dma + VDPU383_PRIME_RPS);
	regs[131] = cpu_to_le32(dma + VDPU383_PRIME_PPS);
	regs[140] = cpu_to_le32(dma + VDPU383_PRIME_STREAM_RCB);
	regs[141] = cpu_to_le32(0xc0);
	regs[148] = cpu_to_le32(dma + VDPU383_PRIME_INTRA_RCB);
	regs[149] = cpu_to_le32(0x200);
	regs[168] = cpu_to_le32(dma + VDPU383_PRIME_OUTPUT);
	regs[216] = cpu_to_le32(dma + VDPU383_PRIME_COLMV);

	/* Link node header followed by the register segments above. */
	regs[0] = cpu_to_le32(dma + VDPU383_PRIME_OUTPUT);
	regs[1] = cpu_to_le32(0x76543212);
	regs[2] = cpu_to_le32(dma + VDPU383_PRIME_DEBUG);
	regs[3] = cpu_to_le32(dma + VDPU383_PRIME_REGS0);
	regs[4] = cpu_to_le32(dma + VDPU383_PRIME_REGS1);
	regs[5] = cpu_to_le32(dma + VDPU383_PRIME_REGS2);

	return 0;
}

int rkvdec_vdpu383_prime_h264(struct rkvdec_dev *rkvdec)
{
	void __iomem *link = rkvdec->link;
	u32 status;
	int ret;

	/* Link-mode status belongs to the priming task, not a V4L2 job. */
	disable_irq(rkvdec->irq);
	writel(0xffff0000, link + VDPU383_LINK_INT_EN);
	writel(0xffff0000, link + VDPU383_LINK_STA_INT);
	writel(VDPU383_PRIME_IRQ_DISABLE, link + VDPU383_LINK_IP_ENABLE);
	writel(0x7ffff, link + VDPU383_LINK_TIMEOUT_THRESHOLD);
	writel(0x10001, link + VDPU383_PRIME_LINK_CTRL);
	writel(lower_32_bits(rkvdec->h264_priming_dma) + VDPU383_PRIME_NODE,
	       link + VDPU383_PRIME_LINK_ADDR);
	writel(1, link + VDPU383_PRIME_LINK_MODE);
	writel(1, link + VDPU383_PRIME_LINK_ENABLE);
	writel(1, link + VDPU383_PRIME_LINK_COMMIT);

	ret = read_poll_timeout(readl, status, status & VDPU383_STA_INT_ALL,
				100, 20000, true, link + VDPU383_LINK_STA_INT);

	writel(0xffff0000, link + VDPU383_LINK_INT_EN);
	writel(0xffff0000, link + VDPU383_LINK_STA_INT);
	writel(0, link + VDPU383_PRIME_LINK_CTRL);
	writel(0, link + VDPU383_PRIME_LINK_MODE);
	writel(0, link + VDPU383_PRIME_LINK_ENABLE);
	writel(0, link + VDPU383_LINK_IP_ENABLE);
	/* Let the link controller finish switching back to single-frame mode. */
	readl(link + VDPU383_LINK_IP_ENABLE);
	udelay(5);
	enable_irq(rkvdec->irq);

	dev_dbg(rkvdec->dev, "H.264 priming status %#x, poll result %d\n", status, ret);

	if (ret)
		return ret;

	if ((status & VDPU383_STA_INT_ALL) != VDPU383_STA_INT_DEC_RDY_STA)
		return -EIO;

	return 0;
}
