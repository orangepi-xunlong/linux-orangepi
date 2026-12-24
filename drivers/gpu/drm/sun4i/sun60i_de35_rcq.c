// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Copyright (C) 2026 Alastair D'Silva <alastair@d-silva.org>
 */

#include <linux/bitfield.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/regmap.h>
#include <linux/slab.h>

#include "sun60i_de35_rcq.h"
#include "sun8i_mixer.h"

#define SUN60I_DE35_TOP_RCQ_CTL_UPDATE		BIT(0)
#define SUN60I_DE35_TOP_GLB_STATUS_RCQ_FINISH	BIT(2)
#define SUN60I_DE35_RCQ_DW0_LEN_MASK		GENMASK(23, 0)
#define SUN60I_DE35_RCQ_DW0_HADDR_MASK		GENMASK(31, 24)
#define SUN60I_DE35_RCQ_HEAD_DIRTY		BIT(0)

struct sun60i_de35_rcq_block {
	u32	offset;
	u32	size;
	u32	slab_off;
	bool	dirty;
};

struct sun60i_de35_rcq {
	struct device			*dev;
	void __iomem			*mmio;
	u32				de_base_offset;
	void				*slab;
	dma_addr_t			slab_dma;
	size_t				slab_size;
	unsigned int			num_blocks;
	struct sun60i_de35_rcq_block	blocks[];
};

static struct sun60i_de35_rcq_block *
sun60i_de35_rcq_find_block(struct sun60i_de35_rcq *rcq, unsigned int reg)
{
	unsigned int i;

	for (i = 0; i < rcq->num_blocks; i++) {
		struct sun60i_de35_rcq_block *blk = &rcq->blocks[i];

		if (reg >= blk->offset && reg < blk->offset + blk->size)
			return blk;
	}

	return NULL;
}

static int sun60i_de35_rcq_reg_write(void *context, unsigned int reg,
				     unsigned int val)
{
	struct sun60i_de35_rcq *rcq = context;
	struct sun60i_de35_rcq_block *blk;

	blk = sun60i_de35_rcq_find_block(rcq, reg);
	if (blk) {
		__le32 *slot = rcq->slab + blk->slab_off + (reg - blk->offset);

		*slot = cpu_to_le32(val);
		blk->dirty = true;
		return 0;
	}

	writel(val, rcq->mmio + reg);
	return 0;
}

static int sun60i_de35_rcq_reg_read(void *context, unsigned int reg,
				    unsigned int *val)
{
	struct sun60i_de35_rcq *rcq = context;
	struct sun60i_de35_rcq_block *blk;

	blk = sun60i_de35_rcq_find_block(rcq, reg);
	if (blk) {
		__le32 *slot = rcq->slab + blk->slab_off + (reg - blk->offset);

		*val = le32_to_cpu(*slot);
		return 0;
	}

	*val = readl(rcq->mmio + reg);
	return 0;
}

static const struct regmap_bus sun60i_de35_rcq_regmap_bus = {
	.reg_write = sun60i_de35_rcq_reg_write,
	.reg_read = sun60i_de35_rcq_reg_read,
};

struct regmap *
sun60i_de35_rcq_regmap_init(struct device *dev, void __iomem *mmio,
			    u32 de_base_offset,
			    const struct sun60i_de35_rcq_block_desc *descs,
			    unsigned int num_blocks,
			    const struct regmap_config *config,
			    struct sun60i_de35_rcq **rcq_out)
{
	struct sun60i_de35_rcq *rcq;
	size_t slab_off = 0;
	unsigned int i;

	rcq = devm_kzalloc(dev, struct_size(rcq, blocks, num_blocks),
			   GFP_KERNEL);
	if (!rcq)
		return ERR_PTR(-ENOMEM);

	rcq->dev = dev;
	rcq->mmio = mmio;
	rcq->de_base_offset = de_base_offset;
	rcq->num_blocks = num_blocks;

	for (i = 0; i < num_blocks; i++) {
		rcq->blocks[i].offset = descs[i].offset;
		rcq->blocks[i].size = descs[i].size;
		rcq->blocks[i].slab_off = slab_off;
		slab_off += ALIGN(descs[i].size, 64);
	}

	rcq->slab_size = slab_off;
	/*
	 * Coherent allocations are zeroed; do not read back hardware SRAM
	 * because DE3.5 channel registers contain uninitialized reset values.
	 */
	rcq->slab = dmam_alloc_coherent(dev, rcq->slab_size, &rcq->slab_dma,
					GFP_KERNEL);
	if (!rcq->slab)
		return ERR_PTR(-ENOMEM);

	for (i = 0; i < num_blocks; i++)
		rcq->blocks[i].dirty = true;

	*rcq_out = rcq;

	return devm_regmap_init(dev, &sun60i_de35_rcq_regmap_bus, rcq,
				config);
}

static unsigned int
sun60i_de35_rcq_collect(struct sun60i_de35_rcq *rcq,
			struct sun60i_de35_rcq_head *heads,
			unsigned int count, unsigned int max_heads, u32 mask)
{
	unsigned int i;

	if (!rcq)
		return count;

	for (i = 0; i < rcq->num_blocks; i++) {
		struct sun60i_de35_rcq_block *blk = &rcq->blocks[i];
		dma_addr_t addr;

		/* Each physical plane occupies a 128 KiB bank. */
		if (!(mask & BIT(blk->offset >> 17)))
			continue;
		if (!blk->dirty)
			continue;

		if (count >= max_heads) {
			WARN_ON_ONCE(1);
			break;
		}

		addr = rcq->slab_dma + blk->slab_off;
		heads[count].low_addr = cpu_to_le32(lower_32_bits(addr));
		heads[count].dw0 = cpu_to_le32(FIELD_PREP(SUN60I_DE35_RCQ_DW0_LEN_MASK,
							  blk->size) |
					       FIELD_PREP(SUN60I_DE35_RCQ_DW0_HADDR_MASK,
							  upper_32_bits(addr)));
		heads[count].dirty = cpu_to_le32(SUN60I_DE35_RCQ_HEAD_DIRTY);
		heads[count].reg_offset = cpu_to_le32(rcq->de_base_offset +
						      blk->offset);
		blk->dirty = false;
		count++;
	}

	return count;
}

int sun60i_de35_rcq_wait_idle(struct regmap *top_regs, unsigned int id)
{
	u32 base = id * SUN60I_DE35_DISPLAY_STRIDE;
	u32 val;

	return regmap_read_poll_timeout(top_regs, base + SUN60I_DE35_TOP_RCQ_CTL,
					val, !(val & SUN60I_DE35_TOP_RCQ_CTL_UPDATE),
					100, 50000);
}

/*
 * Each CRTC owns a separate queue and a disjoint set of plane banks.
 */
int sun60i_de35_rcq_commit(struct regmap *top_regs, unsigned int id,
			   u32 channel_mask, struct sun60i_de35_rcq *rcq_a,
			   struct sun60i_de35_rcq *rcq_b,
			   struct sun60i_de35_rcq_head *heads,
			   dma_addr_t heads_dma, unsigned int max_heads)
{
	u32 base = id * SUN60I_DE35_DISPLAY_STRIDE;
	unsigned int count = 0;
	u32 status;
	int ret;

	ret = sun60i_de35_rcq_wait_idle(top_regs, id);
	if (ret)
		return ret;

	count = sun60i_de35_rcq_collect(rcq_a, heads, count, max_heads, ~0U);
	count = sun60i_de35_rcq_collect(rcq_b, heads, count, max_heads, channel_mask);
	if (!count)
		return 0;

	/* Ensure descriptor and shadow register writes reach memory before DMA */
	dma_wmb();

	regmap_write(top_regs, base + SUN60I_DE35_TOP_GLB_STATUS,
		     SUN60I_DE35_TOP_GLB_STATUS_RCQ_FINISH);
	regmap_write(top_regs, base + SUN60I_DE35_TOP_RCQ_HADDR_L,
		     lower_32_bits(heads_dma));
	regmap_write(top_regs, base + SUN60I_DE35_TOP_RCQ_HADDR_H,
		     upper_32_bits(heads_dma));
	regmap_write(top_regs, base + SUN60I_DE35_TOP_RCQ_LEN,
		     count * sizeof(*heads));
	regmap_write(top_regs, base + SUN60I_DE35_TOP_RCQ_CTL,
		     SUN60I_DE35_TOP_RCQ_CTL_UPDATE);

	/*
	 * The TCON vblank can arrive before the RCQ applies the new scanout
	 * address. Keep the old plane state alive until the queue has finished.
	 */
	return regmap_read_poll_timeout(top_regs,
					base + SUN60I_DE35_TOP_GLB_STATUS,
					status,
					status & SUN60I_DE35_TOP_GLB_STATUS_RCQ_FINISH,
					100, 50000);
}
