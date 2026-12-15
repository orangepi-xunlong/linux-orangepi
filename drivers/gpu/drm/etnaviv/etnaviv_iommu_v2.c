// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2016-2018 Etnaviv Project
 */

#include <kunit/visibility.h>
#include <linux/bitops.h>
#include <linux/dma-mapping.h>
#include <linux/platform_device.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>

#include "etnaviv_cmdbuf.h"
#include "etnaviv_gpu.h"
#include "etnaviv_mmu.h"
#include "state.xml.h"
#include "state_hi.xml.h"

#define MMUv2_PTE_PRESENT		BIT(0)
#define MMUv2_PTE_EXCEPTION		BIT(1)
#define MMUv2_PTE_WRITEABLE		BIT(2)

#define MMUv2_MTLB_MASK			0xffc00000
#define MMUv2_MTLB_SHIFT		22
#define MMUv2_STLB_MASK			0x003ff000
#define MMUv2_STLB_SHIFT		12

#define MMUv2_MODE1K_MTLB_MASK		0xff000000
#define MMUv2_MODE1K_MTLB_SHIFT		24
#define MMUv2_MODE1K_STLB_MASK		0x00fff000
#define MMUv2_MODE1K_MAX_MTLB_ENTRIES	256

static struct etnaviv_iommuv2_context *
to_v2_context(struct etnaviv_iommu_context *context)
{
	return container_of(context, struct etnaviv_iommuv2_context, base);
}

static void etnaviv_iommuv2_free(struct etnaviv_iommu_context *context)
{
	struct etnaviv_iommuv2_context *v2_context = to_v2_context(context);
	bool pdmode = context->global->v2.is_pdmode;
	int i;

	drm_mm_takedown(&context->mm);

	for (i = 0; i < MMUv2_MAX_STLB_ENTRIES; i++) {
		if (v2_context->stlb_cpu[i]) {
			size_t sz = (pdmode && i > 0) ? SZ_16K : SZ_4K;

			dma_free_wc(context->global->dev, sz,
				    v2_context->stlb_cpu[i],
				    v2_context->stlb_dma[i]);
		}
	}

	dma_free_wc(context->global->dev, SZ_4K, v2_context->mtlb_cpu,
		    v2_context->mtlb_dma);

	clear_bit(v2_context->id, context->global->v2.pta_alloc);

	vfree(v2_context);
}
static u32 etnaviv_iommuv2_pdmode_safe_pte(struct etnaviv_iommu_global *global)
{
	dma_addr_t bad = global->bad_page_dma;
	u32 entry = (lower_32_bits(bad) & 0xfffff000U) |
		    MMUv2_PTE_PRESENT | MMUv2_PTE_EXCEPTION |
		    MMUv2_PTE_WRITEABLE;

	if (IS_ENABLED(CONFIG_PHYS_ADDR_T_64BIT))
		entry |= (upper_32_bits(bad) & 0xff) << 4;

	return entry;
}

static int
etnaviv_iommuv2_ensure_stlb(struct etnaviv_iommuv2_context *v2_context,
			    int stlb)
{
	bool pdmode = v2_context->base.global->v2.is_pdmode;
	size_t sz = (pdmode && stlb > 0) ? SZ_16K : SZ_4K;
	u32 fill = (pdmode && stlb > 0) ?
		   etnaviv_iommuv2_pdmode_safe_pte(v2_context->base.global) :
		   MMUv2_PTE_EXCEPTION;

	if (v2_context->stlb_cpu[stlb])
		return 0;

	v2_context->stlb_cpu[stlb] =
			dma_alloc_wc(v2_context->base.global->dev, sz,
				     &v2_context->stlb_dma[stlb],
				     GFP_KERNEL);

	if (!v2_context->stlb_cpu[stlb])
		return -ENOMEM;

	memset32(v2_context->stlb_cpu[stlb], fill, sz / sizeof(u32));
	dma_wmb();

	v2_context->mtlb_cpu[stlb] =
			v2_context->stlb_dma[stlb] | MMUv2_PTE_PRESENT;
	dma_wmb();

	return 0;
}

static int etnaviv_iommuv2_map(struct etnaviv_iommu_context *context,
			       unsigned long iova, phys_addr_t paddr,
			       size_t size, int prot)
{
	struct etnaviv_iommuv2_context *v2_context = to_v2_context(context);
	bool pdmode = context->global->v2.is_pdmode;
	int mtlb_entry, stlb_entry, ret;
	u32 entry = lower_32_bits(paddr) | MMUv2_PTE_PRESENT;

	if (size != SZ_4K)
		return -EINVAL;

	if (pdmode)
		entry |= MMUv2_PTE_EXCEPTION;

	if (IS_ENABLED(CONFIG_PHYS_ADDR_T_64BIT))
		entry |= (upper_32_bits(paddr) & 0xff) << 4;

	if (prot & ETNAVIV_PROT_WRITE)
		entry |= MMUv2_PTE_WRITEABLE;

	if (pdmode) {
		mtlb_entry = (iova & MMUv2_MODE1K_MTLB_MASK) >>
			     MMUv2_MODE1K_MTLB_SHIFT;
		stlb_entry = (iova & MMUv2_MODE1K_STLB_MASK) >>
			     MMUv2_STLB_SHIFT;
	} else {
		mtlb_entry = (iova & MMUv2_MTLB_MASK) >> MMUv2_MTLB_SHIFT;
		stlb_entry = (iova & MMUv2_STLB_MASK) >> MMUv2_STLB_SHIFT;
	}

	ret = etnaviv_iommuv2_ensure_stlb(v2_context, mtlb_entry);
	if (ret)
		return ret;

	v2_context->stlb_cpu[mtlb_entry][stlb_entry] = entry;
	dma_wmb();

	return 0;
}

static size_t etnaviv_iommuv2_unmap(struct etnaviv_iommu_context *context,
				    unsigned long iova, size_t size)
{
	struct etnaviv_iommuv2_context *etnaviv_domain = to_v2_context(context);
	bool pdmode = context->global->v2.is_pdmode;
	int mtlb_entry, stlb_entry;

	if (size != SZ_4K)
		return -EINVAL;

	if (pdmode) {
		mtlb_entry = (iova & MMUv2_MODE1K_MTLB_MASK) >>
			     MMUv2_MODE1K_MTLB_SHIFT;
		stlb_entry = (iova & MMUv2_MODE1K_STLB_MASK) >>
			     MMUv2_STLB_SHIFT;
	} else {
		mtlb_entry = (iova & MMUv2_MTLB_MASK) >> MMUv2_MTLB_SHIFT;
		stlb_entry = (iova & MMUv2_STLB_MASK) >> MMUv2_STLB_SHIFT;
	}

	etnaviv_domain->stlb_cpu[mtlb_entry][stlb_entry] = pdmode ?
		etnaviv_iommuv2_pdmode_safe_pte(context->global) :
		MMUv2_PTE_EXCEPTION;
	dma_wmb();

	return SZ_4K;
}

static size_t etnaviv_iommuv2_dump_size(struct etnaviv_iommu_context *context)
{
	struct etnaviv_iommuv2_context *v2_context = to_v2_context(context);
	bool pdmode = context->global->v2.is_pdmode;
	int max_entries = pdmode ? MMUv2_MODE1K_MAX_MTLB_ENTRIES :
				   MMUv2_MAX_STLB_ENTRIES;
	size_t dump_size = SZ_4K;
	int i;

	for (i = 0; i < max_entries; i++)
		if (v2_context->mtlb_cpu[i] & MMUv2_PTE_PRESENT)
			dump_size += (pdmode && i > 0) ? SZ_16K : SZ_4K;

	return dump_size;
}

static void etnaviv_iommuv2_dump(struct etnaviv_iommu_context *context, void *buf)
{
	struct etnaviv_iommuv2_context *v2_context = to_v2_context(context);
	bool pdmode = context->global->v2.is_pdmode;
	int max_entries = pdmode ? MMUv2_MODE1K_MAX_MTLB_ENTRIES :
				   MMUv2_MAX_STLB_ENTRIES;
	int i;

	memcpy(buf, v2_context->mtlb_cpu, SZ_4K);
	buf += SZ_4K;
	for (i = 0; i < max_entries; i++)
		if (v2_context->mtlb_cpu[i] & MMUv2_PTE_PRESENT) {
			size_t sz = (pdmode && i > 0) ? SZ_16K : SZ_4K;

			memcpy(buf, v2_context->stlb_cpu[i], sz);
			buf += sz;
		}
}

static void etnaviv_iommuv2_restore_nonsec(struct etnaviv_gpu *gpu,
	struct etnaviv_iommu_context *context)
{
	struct etnaviv_iommuv2_context *v2_context = to_v2_context(context);
	u16 prefetch;

	/* If the MMU is already enabled the state is still there. */
	if (gpu_read(gpu, VIVS_MMUv2_CONTROL) & VIVS_MMUv2_CONTROL_ENABLE)
		return;

	if (gpu->mmu_context)
		etnaviv_iommu_context_put(gpu->mmu_context);
	gpu->mmu_context = etnaviv_iommu_context_get(context);

	prefetch = etnaviv_buffer_config_mmuv2(gpu,
				(u32)v2_context->mtlb_dma,
				(u32)context->global->bad_page_dma);
	etnaviv_gpu_start_fe(gpu, (u32)etnaviv_cmdbuf_get_pa(&gpu->buffer),
			     prefetch);
	etnaviv_gpu_wait_idle(gpu, 100);

	gpu_write(gpu, VIVS_MMUv2_CONTROL, VIVS_MMUv2_CONTROL_ENABLE);
}

VISIBLE_IF_KUNIT
void etnaviv_iommuv2_restore_sec(struct etnaviv_gpu *gpu,
				 struct etnaviv_iommu_context *context)
{
	struct etnaviv_iommuv2_context *v2_context = to_v2_context(context);
	u16 prefetch;

	/* If the MMU is already enabled the state is still there. */
	if (gpu_read(gpu, VIVS_MMUv2_SEC_CONTROL) & VIVS_MMUv2_SEC_CONTROL_ENABLE)
		return;

	if (gpu->mmu_context)
		etnaviv_iommu_context_put(gpu->mmu_context);
	gpu->mmu_context = etnaviv_iommu_context_get(context);

	gpu_write(gpu, VIVS_MMUv2_NONSEC_SAFE_ADDR_LOW,
		  lower_32_bits(context->global->bad_page_dma));
	gpu_write(gpu, VIVS_MMUv2_SEC_SAFE_ADDR_LOW,
		  lower_32_bits(context->global->bad_page_dma));
	gpu_write(gpu, VIVS_MMUv2_SAFE_ADDRESS_CONFIG,
		  VIVS_MMUv2_SAFE_ADDRESS_CONFIG_NON_SEC_SAFE_ADDR_HIGH(
		  upper_32_bits(context->global->bad_page_dma)) |
		  VIVS_MMUv2_SAFE_ADDRESS_CONFIG_SEC_SAFE_ADDR_HIGH(
		  upper_32_bits(context->global->bad_page_dma)));

	if (gpu->identity.model == 0x9000 && gpu->identity.revision >= 0x9100) {
		u32 pd_entry = (u32)(((v2_context->mtlb_dma >> 12) << 4) |
				     VIVS_MMUv2_CONFIGURATION_MODE_MODE1_K);

		gpu_write(gpu, VIVS_MC_L2_CACHE_CONFIG, 0x00ffffff);
		gpu_write(gpu, VIVS_HI_COMPRESSION_FLAGS,
			  gpu_read(gpu, VIVS_HI_COMPRESSION_FLAGS) | BIT(6));
		gpu_write(gpu, 0x003b4, pd_entry);
		gpu_write(gpu, VIVS_MMUv2_SEC_CONTROL, 0x21);
		return;
	}

	gpu_write(gpu, VIVS_MMUv2_PTA_ADDRESS_LOW,
		  lower_32_bits(context->global->v2.pta_dma));
	gpu_write(gpu, VIVS_MMUv2_PTA_ADDRESS_HIGH,
		  upper_32_bits(context->global->v2.pta_dma));
	gpu_write(gpu, VIVS_MMUv2_PTA_CONTROL, VIVS_MMUv2_PTA_CONTROL_ENABLE);

	context->global->v2.pta_cpu[v2_context->id] = v2_context->mtlb_dma |
				 	 VIVS_MMUv2_CONFIGURATION_MODE_MODE4_K;

	/* trigger a PTA load through the FE */
	prefetch = etnaviv_buffer_config_pta(gpu, v2_context->id);
	etnaviv_gpu_start_fe(gpu, (u32)etnaviv_cmdbuf_get_pa(&gpu->buffer),
			     prefetch);
	etnaviv_gpu_wait_idle(gpu, 100);

	gpu_write(gpu, VIVS_MMUv2_SEC_CONTROL, VIVS_MMUv2_SEC_CONTROL_ENABLE);
}
EXPORT_SYMBOL_IF_KUNIT(etnaviv_iommuv2_restore_sec);

u32 etnaviv_iommuv2_get_mtlb_addr(struct etnaviv_iommu_context *context)
{
	struct etnaviv_iommuv2_context *v2_context = to_v2_context(context);

	return v2_context->mtlb_dma;
}

unsigned short etnaviv_iommuv2_get_pta_id(struct etnaviv_iommu_context *context)
{
	struct etnaviv_iommuv2_context *v2_context = to_v2_context(context);

	return v2_context->id;
}
static void etnaviv_iommuv2_restore(struct etnaviv_gpu *gpu,
				    struct etnaviv_iommu_context *context)
{
	switch (gpu->sec_mode) {
	case ETNA_SEC_NONE:
		etnaviv_iommuv2_restore_nonsec(gpu, context);
		break;
	case ETNA_SEC_KERNEL:
		etnaviv_iommuv2_restore_sec(gpu, context);
		break;
	default:
		WARN(1, "unhandled GPU security mode\n");
		break;
	}
}

const struct etnaviv_iommu_ops etnaviv_iommuv2_ops = {
	.free = etnaviv_iommuv2_free,
	.map = etnaviv_iommuv2_map,
	.unmap = etnaviv_iommuv2_unmap,
	.dump_size = etnaviv_iommuv2_dump_size,
	.dump = etnaviv_iommuv2_dump,
	.restore = etnaviv_iommuv2_restore,
};

struct etnaviv_iommu_context *
etnaviv_iommuv2_context_alloc(struct etnaviv_iommu_global *global)
{
	struct etnaviv_iommuv2_context *v2_context;
	struct etnaviv_iommu_context *context;

	v2_context = vzalloc(sizeof(*v2_context));
	if (!v2_context)
		return NULL;

	mutex_lock(&global->lock);
	v2_context->id = find_first_zero_bit(global->v2.pta_alloc,
					     ETNAVIV_PTA_ENTRIES);
	if (v2_context->id < ETNAVIV_PTA_ENTRIES) {
		set_bit(v2_context->id, global->v2.pta_alloc);
	} else {
		mutex_unlock(&global->lock);
		goto out_free;
	}
	mutex_unlock(&global->lock);

	v2_context->mtlb_cpu = dma_alloc_wc(global->dev, SZ_4K,
					    &v2_context->mtlb_dma, GFP_KERNEL);
	if (!v2_context->mtlb_cpu)
		goto out_free_id;

	memset32(v2_context->mtlb_cpu,
		 global->v2.is_pdmode ? 0 : MMUv2_PTE_EXCEPTION,
		 MMUv2_MAX_STLB_ENTRIES);

	global->v2.pta_cpu[v2_context->id] = v2_context->mtlb_dma;

	context = &v2_context->base;
	context->global = global;
	kref_init(&context->refcount);
	mutex_init(&context->lock);
	INIT_LIST_HEAD(&context->mappings);
	if (global->v2.is_pdmode) {
		drm_mm_init(&context->mm, SZ_16M, (u64)SZ_1G * 4 - SZ_16M);

		/*
		 * VIP9000 PDMODE (0x9202) uses MODE1_K (256 MTLB entries of
		 * 16 MB each). MTLB[0] (0x00000000..0x00ffffff) uses 1 MB
		 * pages (mode 0x8 | Present 0x1 = 0x9) with STLB[0..5] = 0x5
		 * (Present | Writeable, BIT(1)=0) for the 512 KB on-chip VIP
		 * SRAM remapped to 0x00400000. DRAM pages start at 0x01000000
		 * and set BIT(1) (0x3 / 0x7).
		 */
		if (!etnaviv_iommuv2_ensure_stlb(v2_context, 0)) {
			memset32(v2_context->stlb_cpu[0],
				 MMUv2_PTE_PRESENT | MMUv2_PTE_WRITEABLE, 6);
			dma_wmb();
			v2_context->mtlb_cpu[0] = v2_context->stlb_dma[0] |
						  0x8 | MMUv2_PTE_PRESENT;
			dma_wmb();
		}
	} else {
		drm_mm_init(&context->mm, SZ_4K, (u64)SZ_1G * 4 - SZ_4K);
	}

	return context;

out_free_id:
	clear_bit(v2_context->id, global->v2.pta_alloc);
out_free:
	vfree(v2_context);
	return NULL;
}
