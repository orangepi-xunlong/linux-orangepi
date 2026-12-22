/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Copyright (C) 2026 Alastair D'Silva <alastair@d-silva.org>
 */

#ifndef _SUN60I_DE35_RCQ_H_
#define _SUN60I_DE35_RCQ_H_

#include <linux/types.h>

struct device;
struct regmap;

struct sun60i_de35_rcq_block_desc {
	u32	offset;
	u32	size;
};

struct sun60i_de35_rcq_head {
	__le32	low_addr;
	__le32	dw0;
	__le32	dirty;
	__le32	reg_offset;
};

struct sun60i_de35_rcq;

struct regmap_config;

struct regmap *
sun60i_de35_rcq_regmap_init(struct device *dev, void __iomem *mmio,
			    u32 de_base_offset,
			    const struct sun60i_de35_rcq_block_desc *descs,
			    unsigned int num_blocks,
			    const struct regmap_config *config,
			    struct sun60i_de35_rcq **rcq_out);

int sun60i_de35_rcq_wait_idle(struct regmap *top_regs, unsigned int id);

void sun60i_de35_rcq_commit(struct regmap *top_regs, unsigned int id,
			    u32 channel_mask,
			    struct sun60i_de35_rcq *rcq_a,
			    struct sun60i_de35_rcq *rcq_b,
			    struct sun60i_de35_rcq_head *heads,
			    dma_addr_t heads_dma, unsigned int max_heads);

#endif /* _SUN60I_DE35_RCQ_H_ */
