// SPDX-License-Identifier: GPL-2.0-only
/*
 * KUnit tests for Allwinner A733 / T527 VIP9000 NPU support in etnaviv.
 *
 * Copyright (c) 2026 Tim Michals <tcmichals@gmail.com>
 */

#include <kunit/device.h>
#include <kunit/static_stub.h>
#include <kunit/test.h>
#include <linux/completion.h>
#include <linux/dma-fence.h>
#include <linux/kernel.h>
#include <linux/mutex.h>
#include <linux/pm_runtime.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>

#include "cmdstream.xml.h"
#include "common.xml.h"
#include "etnaviv_buffer.h"
#include "etnaviv_cmdbuf.h"
#include "etnaviv_gpu.h"
#include "etnaviv_mmu.h"
#include "state.xml.h"
#include "state_hi.xml.h"

#define KUNIT_GPU_MMIO_BASE	((void __iomem *)0x40000000UL)
#define KUNIT_GPU_REG_SPAN	0x4000U
#define KUNIT_GPU_MAX_WRITES	128

struct etna_reg_write {
	u32 reg;
	u32 val;
	bool power;
};

struct etna_kunit_ctx {
	struct etnaviv_gpu gpu;
	u32 regs[KUNIT_GPU_REG_SPAN / 4];

	struct etna_reg_write writes[KUNIT_GPU_MAX_WRITES];
	unsigned int num_writes;
	unsigned int num_reads;

	/* Scripted VIVS_HI_IDLE_STATE read sequence */
	unsigned int idle_seq_len;
	unsigned int idle_seq_idx;
	u32 idle_seq[8];
	u32 idle_default;

	/* Clock control read-only status bits OR'd on reads */
	u32 clock_ctrl_status;
};

static struct etna_kunit_ctx *g_etna_ctx;

static void etna_reset_log(struct etna_kunit_ctx *ctx)
{
	ctx->num_writes = 0;
	ctx->num_reads = 0;
}

static bool etna_saw_write(const struct etna_kunit_ctx *ctx, bool power,
			   u32 reg, u32 *val_out)
{
	unsigned int i;

	for (i = 0; i < ctx->num_writes; i++) {
		if (ctx->writes[i].power == power && ctx->writes[i].reg == reg) {
			if (val_out)
				*val_out = ctx->writes[i].val;
			return true;
		}
	}

	return false;
}

static void etna_record_write(struct etna_kunit_ctx *ctx, u32 reg, u32 data,
			      bool power)
{
	if (ctx->num_writes < KUNIT_GPU_MAX_WRITES) {
		ctx->writes[ctx->num_writes].reg = reg;
		ctx->writes[ctx->num_writes].val = data;
		ctx->writes[ctx->num_writes].power = power;
	}
	ctx->num_writes++;

	if (reg < KUNIT_GPU_REG_SPAN)
		ctx->regs[reg / 4] = data;
}

static u32 mock_gpu_read(struct etnaviv_gpu *gpu, u32 reg)
{
	struct etna_kunit_ctx *ctx = g_etna_ctx;

	ctx->num_reads++;

	if (reg == VIVS_HI_IDLE_STATE) {
		if (ctx->idle_seq_idx < ctx->idle_seq_len)
			return ctx->idle_seq[ctx->idle_seq_idx++];
		return ctx->idle_default;
	}

	if (reg == VIVS_HI_CLOCK_CONTROL && reg < KUNIT_GPU_REG_SPAN)
		return ctx->regs[reg / 4] | ctx->clock_ctrl_status;

	return reg < KUNIT_GPU_REG_SPAN ? ctx->regs[reg / 4] : 0;
}

static void mock_gpu_write(struct etnaviv_gpu *gpu, u32 reg, u32 data)
{
	etna_record_write(g_etna_ctx, reg, data, false);
}

static u32 mock_gpu_read_power(struct etnaviv_gpu *gpu, u32 reg)
{
	u32 fixed = gpu_fix_power_address(gpu, reg);

	return mock_gpu_read(gpu, fixed);
}

static void mock_gpu_write_power(struct etnaviv_gpu *gpu, u32 reg, u32 data)
{
	u32 fixed = gpu_fix_power_address(gpu, reg);

	etna_record_write(g_etna_ctx, fixed, data, true);
}

static void etna_kunit_cleanup(void *data)
{
	g_etna_ctx = NULL;
}

static struct etna_kunit_ctx *etna_kunit_init_ctx(struct kunit *test)
{
	struct etna_kunit_ctx *ctx;
	struct device *dev;
	int ret;

	dev = kunit_device_register(test, "etnaviv-kunit");
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, dev);

	ctx = kunit_kzalloc(test, sizeof(*ctx), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, ctx);

	ctx->gpu.dev = dev;
	ctx->gpu.mmio = KUNIT_GPU_MMIO_BASE;
	ctx->gpu.fe_waitcycles = 200;
	mutex_init(&ctx->gpu.lock);
	spin_lock_init(&ctx->gpu.fence_spinlock);
	init_completion(&ctx->gpu.event_free);

	g_etna_ctx = ctx;
	ret = kunit_add_action_or_reset(test, etna_kunit_cleanup, ctx);
	KUNIT_ASSERT_EQ(test, ret, 0);

	kunit_activate_static_stub(test, gpu_read, mock_gpu_read);
	kunit_activate_static_stub(test, gpu_write, mock_gpu_write);
	kunit_activate_static_stub(test, gpu_read_power, mock_gpu_read_power);
	kunit_activate_static_stub(test, gpu_write_power, mock_gpu_write_power);

	return ctx;
}

static void test_hwdb_sunxi_npu_entries(struct kunit *test)
{
	struct etna_kunit_ctx *ctx = etna_kunit_init_ctx(test);
	struct etnaviv_chip_identity *id = &ctx->gpu.identity;

	/* Allwinner A733 VIP9000 (model 0x9000, rev 0x9202) */
	memset(id, 0, sizeof(*id));
	id->model = 0x9000;
	id->revision = 0x9202;
	id->product_id = 0x5090009;
	id->customer_id = 0x1000003b;
	id->eco_id = 0x8000000;
	KUNIT_ASSERT_TRUE(test, etnaviv_fill_identity_from_hwdb(&ctx->gpu));
	KUNIT_EXPECT_EQ(test, id->nn_core_count, 8U);
	KUNIT_EXPECT_EQ(test, id->shader_core_count, 1U);
	KUNIT_EXPECT_NE(test, id->features, 0U);

	/* Allwinner T527 / A523 VIP9000 (model 0x9000, rev 0x9003) */
	memset(id, 0, sizeof(*id));
	id->model = 0x9000;
	id->revision = 0x9003;
	id->product_id = 0x5090009;
	id->customer_id = 0x10000016;
	id->eco_id = 0x6000000;
	KUNIT_ASSERT_TRUE(test, etnaviv_fill_identity_from_hwdb(&ctx->gpu));
	KUNIT_EXPECT_EQ(test, id->nn_core_count, 6U);
	KUNIT_EXPECT_EQ(test, id->shader_core_count, 1U);

	/* Unknown silicon revision must fail lookup */
	memset(id, 0, sizeof(*id));
	id->model = 0x9000;
	id->revision = 0x9999;
	id->product_id = 0x5090009;
	KUNIT_EXPECT_FALSE(test, etnaviv_fill_identity_from_hwdb(&ctx->gpu));
}

static void test_iommuv2_restore_sec_a733_pdmode(struct kunit *test)
{
	struct etna_kunit_ctx *ctx = etna_kunit_init_ctx(test);
	struct etnaviv_iommu_global global = {};
	struct etnaviv_iommuv2_context *v2_ctx;
	u32 val = 0;

	v2_ctx = kunit_kzalloc(test, sizeof(*v2_ctx), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, v2_ctx);

	ctx->gpu.identity.model = 0x9000;
	ctx->gpu.identity.revision = 0x9202;
	global.bad_page_dma = 0x00000001deadb000ULL;
	kref_init(&v2_ctx->base.refcount);
	v2_ctx->base.global = &global;
	v2_ctx->mtlb_dma = 0x41234000ULL;

	ctx->regs[VIVS_MMUv2_SEC_CONTROL / 4] = 0;
	ctx->regs[VIVS_HI_COMPRESSION_FLAGS / 4] = BIT(2);
	etna_reset_log(ctx);

	etnaviv_iommuv2_restore_sec(&ctx->gpu, &v2_ctx->base);

	/* Verify safe addresses (low & high 32-bit), PDMODE reg 0x003b4, SEC_CONTROL=0x21 */
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_MMUv2_NONSEC_SAFE_ADDR_LOW,
					       &val));
	KUNIT_EXPECT_EQ(test, val, 0xdeadb000U);
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_MMUv2_SAFE_ADDRESS_CONFIG,
					       &val));
	KUNIT_EXPECT_EQ(test, val,
			(u32)(VIVS_MMUv2_SAFE_ADDRESS_CONFIG_NON_SEC_SAFE_ADDR_HIGH(1) |
			      VIVS_MMUv2_SAFE_ADDRESS_CONFIG_SEC_SAFE_ADDR_HIGH(1)));

	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_MC_L2_CACHE_CONFIG, &val));
	KUNIT_EXPECT_EQ(test, val, 0x00ffffffU);

	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_HI_COMPRESSION_FLAGS, &val));
	KUNIT_EXPECT_EQ(test, val, (u32)(BIT(2) | BIT(6)));

	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false, 0x003b4, &val));
	KUNIT_EXPECT_EQ(test, val,
			(u32)(((v2_ctx->mtlb_dma >> 12) << 4) |
			      VIVS_MMUv2_CONFIGURATION_MODE_MODE1_K));

	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_MMUv2_SEC_CONTROL, &val));
	KUNIT_EXPECT_EQ(test, val, 0x21U);

	/* Must NOT touch PTA registers on A733 PDMODE path */
	KUNIT_EXPECT_FALSE(test, etna_saw_write(ctx, false,
						VIVS_MMUv2_PTA_CONTROL, NULL));
	KUNIT_EXPECT_PTR_EQ(test, ctx->gpu.mmu_context, &v2_ctx->base);
	KUNIT_EXPECT_EQ(test, kref_read(&v2_ctx->base.refcount), 2U);
}

static void test_iommuv2_restore_sec_t527_pta_mode(struct kunit *test)
{
	struct etna_kunit_ctx *ctx = etna_kunit_init_ctx(test);
	struct etnaviv_iommu_global global = {};
	struct etnaviv_iommuv2_context *v2_ctx;
	struct etnaviv_cmdbuf_suballoc suballoc = {};
	u64 *pta_cpu;
	u32 val = 0;

	v2_ctx = kunit_kzalloc(test, sizeof(*v2_ctx), GFP_KERNEL);
	pta_cpu = kunit_kzalloc(test, ETNAVIV_PTA_SIZE, GFP_KERNEL);
	suballoc.vaddr = kunit_kzalloc(test, SZ_4K, GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, v2_ctx);
	KUNIT_ASSERT_NOT_NULL(test, pta_cpu);
	KUNIT_ASSERT_NOT_NULL(test, suballoc.vaddr);
	suballoc.paddr = 0x50000000ULL;

	ctx->gpu.identity.model = 0x9000;
	ctx->gpu.identity.revision = 0x9003;
	ctx->gpu.sec_mode = ETNA_SEC_KERNEL;
	ctx->gpu.idle_mask = VIVS_HI_IDLE_STATE_FE;
	ctx->gpu.buffer.suballoc = &suballoc;
	ctx->gpu.buffer.vaddr = suballoc.vaddr;
	ctx->gpu.buffer.size = SZ_4K;

	global.bad_page_dma = 0x0000000040000000ULL;
	global.v2.pta_cpu = pta_cpu;
	global.v2.pta_dma = 0x0000000123456000ULL;

	kref_init(&v2_ctx->base.refcount);
	v2_ctx->base.global = &global;
	v2_ctx->id = 2;
	v2_ctx->mtlb_dma = 0x42000000ULL;

	ctx->idle_default = 0x7fffffffU;
	mutex_lock(&ctx->gpu.lock);
	etnaviv_iommuv2_restore_sec(&ctx->gpu, &v2_ctx->base);
	mutex_unlock(&ctx->gpu.lock);

	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_MMUv2_PTA_ADDRESS_LOW,
					       &val));
	KUNIT_EXPECT_EQ(test, val, 0x23456000U);
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_MMUv2_PTA_ADDRESS_HIGH,
					       &val));
	KUNIT_EXPECT_EQ(test, val, 1U);
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_MMUv2_PTA_CONTROL, &val));
	KUNIT_EXPECT_EQ(test, val, (u32)VIVS_MMUv2_PTA_CONTROL_ENABLE);
	KUNIT_EXPECT_EQ(test, pta_cpu[2],
			(u64)(v2_ctx->mtlb_dma |
			      VIVS_MMUv2_CONFIGURATION_MODE_MODE4_K));

	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_MMUv2_SEC_CONTROL, &val));
	KUNIT_EXPECT_EQ(test, val, (u32)VIVS_MMUv2_SEC_CONTROL_ENABLE);
	KUNIT_EXPECT_FALSE(test, etna_saw_write(ctx, false, 0x003b4, NULL));
}

static void test_iommuv2_restore_sec_already_enabled_skips(struct kunit *test)
{
	struct etna_kunit_ctx *ctx = etna_kunit_init_ctx(test);
	struct etnaviv_iommu_global global = {};
	struct etnaviv_iommuv2_context *v2_ctx;

	v2_ctx = kunit_kzalloc(test, sizeof(*v2_ctx), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, v2_ctx);

	ctx->gpu.identity.model = 0x9000;
	ctx->gpu.identity.revision = 0x9202;
	kref_init(&v2_ctx->base.refcount);
	v2_ctx->base.global = &global;

	ctx->regs[VIVS_MMUv2_SEC_CONTROL / 4] = VIVS_MMUv2_SEC_CONTROL_ENABLE;
	etna_reset_log(ctx);

	etnaviv_iommuv2_restore_sec(&ctx->gpu, &v2_ctx->base);

	KUNIT_EXPECT_EQ(test, ctx->num_writes, 0U);
	KUNIT_EXPECT_NULL(test, ctx->gpu.mmu_context);
}

static void test_hw_reset_sec_kernel_and_retry(struct kunit *test)
{
	struct etna_kunit_ctx *ctx = etna_kunit_init_ctx(test);
	u32 val = 0;

	/* ETNA_SEC_KERNEL: AHB_CONTROL reset + FE-busy retry on 1st attempt */
	ctx->gpu.sec_mode = ETNA_SEC_KERNEL;
	ctx->gpu.freq_scale = 0;
	ctx->clock_ctrl_status = VIVS_HI_CLOCK_CONTROL_IDLE_3D |
				 VIVS_HI_CLOCK_CONTROL_IDLE_2D;
	ctx->idle_seq_len = 2;
	ctx->idle_seq[0] = 0; /* 1st poll: FE busy -> triggers reset retry */
	ctx->idle_seq[1] = VIVS_HI_IDLE_STATE_FE; /* 2nd poll: FE idle */
	etna_reset_log(ctx);

	KUNIT_EXPECT_EQ(test, etnaviv_hw_reset(&ctx->gpu), 0);
	KUNIT_EXPECT_EQ(test, ctx->idle_seq_idx, 2U);
	KUNIT_EXPECT_EQ(test, ctx->gpu.state, ETNA_GPU_STATE_RESET);
	KUNIT_EXPECT_EQ(test, ctx->gpu.fe_waitcycles, 200U);

	/* Final AHB_CONTROL write cleared reset bit, last CLOCK_CONTROL cleared debug disable */
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_MMUv2_AHB_CONTROL, &val));
	KUNIT_EXPECT_EQ(test, ctx->regs[VIVS_MMUv2_AHB_CONTROL / 4], 0U);
	KUNIT_EXPECT_FALSE(test,
			   ctx->regs[VIVS_HI_CLOCK_CONTROL / 4] &
			   VIVS_HI_CLOCK_CONTROL_DISABLE_DEBUG_REGISTERS);

	/* Ensure ETNA_SEC_KERNEL did not use SOFT_RESET */
	for (unsigned int i = 0; i < ctx->num_writes; i++) {
		if (!ctx->writes[i].power &&
		    ctx->writes[i].reg == VIVS_HI_CLOCK_CONTROL)
			KUNIT_EXPECT_FALSE(test,
					   ctx->writes[i].val &
					   VIVS_HI_CLOCK_CONTROL_SOFT_RESET);
	}

	/* ETNA_SEC_NONE: uses SOFT_RESET and never touches AHB_CONTROL */
	ctx->gpu.sec_mode = ETNA_SEC_NONE;
	ctx->idle_seq_len = 1;
	ctx->idle_seq_idx = 0;
	ctx->idle_seq[0] = VIVS_HI_IDLE_STATE_FE;
	etna_reset_log(ctx);

	KUNIT_EXPECT_EQ(test, etnaviv_hw_reset(&ctx->gpu), 0);
	KUNIT_EXPECT_FALSE(test, etna_saw_write(ctx, false,
						VIVS_MMUv2_AHB_CONTROL, NULL));
}

static void test_start_fe_and_enable_mlcg_a733_vs_t527(struct kunit *test)
{
	struct etna_kunit_ctx *ctx = etna_kunit_init_ctx(test);
	u32 val = 0;

	/* A733 VIP9000 MLCG & FE start */
	ctx->gpu.identity.model = 0x9000;
	ctx->gpu.identity.revision = 0x9202;
	ctx->gpu.sec_mode = ETNA_SEC_KERNEL;
	etna_reset_log(ctx);

	etnaviv_gpu_enable_mlcg(&ctx->gpu);
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, true, VIVS_PM_POWER_CONTROLS,
					       &val));
	KUNIT_EXPECT_EQ(test, val, 0x00140021U);
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, true,
					       VIVS_PM_MODULE_CONTROLS, &val));
	KUNIT_EXPECT_EQ(test, val, 0U);

	etna_reset_log(ctx);
	etnaviv_gpu_start_fe(&ctx->gpu, 0x44000000U, 12);
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_FE_COMMAND_ADDRESS, &val));
	KUNIT_EXPECT_EQ(test, val, 0x44000000U);
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_MMUv2_SEC_COMMAND_CONTROL,
					       &val));
	KUNIT_EXPECT_EQ(test, val,
			(u32)(VIVS_MMUv2_SEC_COMMAND_CONTROL_ENABLE |
			      VIVS_MMUv2_SEC_COMMAND_CONTROL_PREFETCH(12)));
	/* A733 >= 0x9100 starts ONLY SEC_COMMAND_CONTROL, not FE_COMMAND_CONTROL */
	KUNIT_EXPECT_FALSE(test, etna_saw_write(ctx, false,
						VIVS_FE_COMMAND_CONTROL, NULL));

	/* T527 VIP9000 (rev 0x9003) generic MLCG & dual FE start */
	ctx->gpu.identity.revision = 0x9003;
	etna_reset_log(ctx);
	etnaviv_gpu_enable_mlcg(&ctx->gpu);
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, true, VIVS_PM_POWER_CONTROLS,
					       &val));
	KUNIT_EXPECT_TRUE(test, val &
			  VIVS_PM_POWER_CONTROLS_ENABLE_MODULE_CLOCK_GATING);
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, true,
					       VIVS_PM_MODULE_CONTROLS, &val));
	KUNIT_EXPECT_TRUE(test, (val &
				 (VIVS_PM_MODULE_CONTROLS_DISABLE_MODULE_CLOCK_GATING_RA_HZ |
				  VIVS_PM_MODULE_CONTROLS_DISABLE_MODULE_CLOCK_GATING_RA_EZ)) ==
				(VIVS_PM_MODULE_CONTROLS_DISABLE_MODULE_CLOCK_GATING_RA_HZ |
				 VIVS_PM_MODULE_CONTROLS_DISABLE_MODULE_CLOCK_GATING_RA_EZ));

	etna_reset_log(ctx);
	etnaviv_gpu_start_fe(&ctx->gpu, 0x45000000U, 7);
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_FE_COMMAND_CONTROL, &val));
	KUNIT_EXPECT_EQ(test, val,
			(u32)(VIVS_FE_COMMAND_CONTROL_ENABLE |
			      VIVS_FE_COMMAND_CONTROL_PREFETCH(7)));
	KUNIT_EXPECT_TRUE(test, etna_saw_write(ctx, false,
					       VIVS_MMUv2_SEC_COMMAND_CONTROL,
					       &val));
	KUNIT_EXPECT_EQ(test, val,
			(u32)(VIVS_MMUv2_SEC_COMMAND_CONTROL_ENABLE |
			      VIVS_MMUv2_SEC_COMMAND_CONTROL_PREFETCH(7)));
}

static const char *etna_kunit_fence_driver_name(struct dma_fence *fence)
{
	return "etnaviv-kunit";
}

static const char *etna_kunit_fence_timeline_name(struct dma_fence *fence)
{
	return "kunit-npu";
}

static const struct dma_fence_ops etna_kunit_fence_ops = {
	.get_driver_name = etna_kunit_fence_driver_name,
	.get_timeline_name = etna_kunit_fence_timeline_name,
};

static void test_npu_threaded_irq_and_wait_idle(struct kunit *test)
{
	struct etna_kunit_ctx *ctx = etna_kunit_init_ctx(test);
	struct dma_fence *fence;
	/* Protects test dma_fence signaling state */
	spinlock_t fence_lock;

	/* Gate check: only model 0x9000 rev >= 0x9100 requires threaded idle wait */
	ctx->gpu.identity.model = 0x9000;
	ctx->gpu.identity.revision = 0x9202;
	KUNIT_EXPECT_TRUE(test, etnaviv_npu_needs_idle_wait(&ctx->gpu));

	ctx->gpu.identity.revision = 0x9003;
	KUNIT_EXPECT_FALSE(test, etnaviv_npu_needs_idle_wait(&ctx->gpu));

	ctx->gpu.identity.model = 0x7000;
	ctx->gpu.identity.revision = 0x9202;
	KUNIT_EXPECT_FALSE(test, etnaviv_npu_needs_idle_wait(&ctx->gpu));

	/* End-to-end threaded IRQ flow for A733 NPU event 3 */
	ctx->gpu.identity.model = 0x9000;
	ctx->gpu.identity.revision = 0x9202;

	fence = kzalloc_obj(*fence);
	KUNIT_ASSERT_NOT_NULL(test, fence);

	spin_lock_init(&fence_lock);
	dma_fence_init(fence, &etna_kunit_fence_ops, &fence_lock, 1, 10);
	ctx->gpu.completed_fence = 9;
	set_bit(3, ctx->gpu.event_bitmap);
	ctx->gpu.event[3].fence = fence;
	ctx->regs[VIVS_HI_INTR_ACKNOWLEDGE / 4] = BIT(3);
	/* Balance event_free()'s pm_runtime_put_autosuspend() */
	pm_runtime_get_noresume(ctx->gpu.dev);

	/* Hard IRQ checks events and defers completion to IRQ thread */
	KUNIT_EXPECT_EQ(test, etnaviv_gpu_irq_handler(10, &ctx->gpu),
			IRQ_WAKE_THREAD);
	KUNIT_EXPECT_EQ(test, atomic_read(&ctx->gpu.npu_pending_events),
			(int)BIT(3));
	KUNIT_EXPECT_FALSE(test, dma_fence_is_signaled(fence));
	KUNIT_EXPECT_TRUE(test, test_bit(3, ctx->gpu.event_bitmap));

	/* Thread checks HI_IDLE_STATE: 0x7ffffffe (FE bit 0 may stay 0) counts as idle */
	ctx->idle_seq_len = 1;
	ctx->idle_seq_idx = 0;
	ctx->idle_seq[0] = 0x7ffffffe;

	KUNIT_EXPECT_EQ(test, etnaviv_gpu_irq_thread(10, &ctx->gpu), IRQ_HANDLED);
	KUNIT_EXPECT_EQ(test, atomic_read(&ctx->gpu.npu_pending_events), 0);
	KUNIT_EXPECT_EQ(test, ctx->gpu.npu_idle_waits, 1ULL);
	KUNIT_EXPECT_EQ(test, ctx->gpu.npu_idle_timeouts, 0ULL);
	KUNIT_EXPECT_TRUE(test, dma_fence_is_signaled(fence));
	KUNIT_EXPECT_EQ(test, ctx->gpu.completed_fence, 10U);
	KUNIT_EXPECT_FALSE(test, test_bit(3, ctx->gpu.event_bitmap));
	KUNIT_EXPECT_NULL(test, ctx->gpu.event[3].fence);
	dma_fence_put(fence);

	/* Any non-FE bit still 0 (0x7ffffffc) causes wait_idle timeout */
	ctx->idle_seq_len = 0;
	ctx->idle_seq_idx = 0;
	ctx->idle_default = 0x7ffffffc;
	etnaviv_npu_wait_idle(&ctx->gpu);
	KUNIT_EXPECT_EQ(test, ctx->gpu.npu_idle_waits, 2ULL);
	KUNIT_EXPECT_EQ(test, ctx->gpu.npu_idle_timeouts, 1ULL);
}

static bool cmdbuf_has_load_state(const u32 *words, unsigned int nwords,
				  u32 reg, u32 expected_val)
{
	u32 hdr = VIV_FE_LOAD_STATE_HEADER_OP_LOAD_STATE |
		  VIV_FE_LOAD_STATE_HEADER_COUNT(1) |
		  VIV_FE_LOAD_STATE_HEADER_OFFSET(reg >> VIV_FE_LOAD_STATE_HEADER_OFFSET__SHR);
	unsigned int i;

	for (i = 0; i + 1 < nwords; i += 2) {
		if (words[i] == hdr && words[i + 1] == expected_val)
			return true;
	}

	return false;
}

static void test_buffer_init_a733_nn_initcmd_vs_t527(struct kunit *test)
{
	struct etna_kunit_ctx *ctx = etna_kunit_init_ctx(test);
	struct etnaviv_iommu_context mmu_ctx = {};
	struct etnaviv_cmdbuf_suballoc suballoc = {};
	u32 *words;
	u16 prefetch_8, prefetch_0, prefetch_4, prefetch_t527;
	unsigned int i;

	suballoc.vaddr = kunit_kzalloc(test, SZ_4K, GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, suballoc.vaddr);
	mmu_ctx.cmdbuf_mapping.iova = 0x80000000U;
	ctx->gpu.mmu_context = &mmu_ctx;
	ctx->gpu.buffer.suballoc = &suballoc;
	ctx->gpu.buffer.vaddr = suballoc.vaddr;
	ctx->gpu.buffer.size = SZ_4K;
	words = suballoc.vaddr;

	mutex_lock(&ctx->gpu.lock);

	/* 1. A733 VIP9000 with nn_core_count = 8 */
	ctx->gpu.identity.model = 0x9000;
	ctx->gpu.identity.revision = 0x9202;
	ctx->gpu.identity.nn_core_count = 8;
	prefetch_8 = etnaviv_buffer_init(&ctx->gpu);

	KUNIT_EXPECT_TRUE(test, cmdbuf_has_load_state(words, prefetch_8 * 2,
						      0x0a28, 0x00000011U));
	KUNIT_EXPECT_TRUE(test, cmdbuf_has_load_state(words, prefetch_8 * 2,
						      0x384c, 0x00000002U));
	KUNIT_EXPECT_TRUE(test, cmdbuf_has_load_state(words, prefetch_8 * 2,
						      0x3848, 0x18010000U));
	for (i = 0; i < 8; i++)
		KUNIT_EXPECT_TRUE(test,
				  cmdbuf_has_load_state(words, prefetch_8 * 2,
							0x3954, 0x03010000U | i));
	KUNIT_EXPECT_TRUE(test, cmdbuf_has_load_state(words, prefetch_8 * 2,
						      0x3884, 0x00020000U));
	KUNIT_EXPECT_TRUE(test, cmdbuf_has_load_state(words, prefetch_8 * 2,
						      0x08b0, 0x0000001fU));
	KUNIT_EXPECT_TRUE(test, cmdbuf_has_load_state(words, prefetch_8 * 2,
						      VIVS_GL_SRAM_REMAP_ADDRESS,
						      0x00400000U));
	KUNIT_EXPECT_TRUE(test, cmdbuf_has_load_state(words, prefetch_8 * 2,
						      VIVS_GL_SEMAPHORE_TOKEN,
						      0x30000701U));

	/* 2. nn_core_count == 0 falls back to 8 NN cores */
	ctx->gpu.identity.nn_core_count = 0;
	prefetch_0 = etnaviv_buffer_init(&ctx->gpu);
	KUNIT_EXPECT_EQ(test, prefetch_0, prefetch_8);

	/* 3. nn_core_count == 4 shrinks the 0x3954 init sequence by 4 pairs */
	ctx->gpu.identity.nn_core_count = 4;
	prefetch_4 = etnaviv_buffer_init(&ctx->gpu);
	KUNIT_EXPECT_EQ(test, prefetch_4, (u16)(prefetch_8 - 4));

	/* 4. T527 (rev 0x9003) emits only WAIT + LINK (2 pairs) */
	ctx->gpu.identity.revision = 0x9003;
	prefetch_t527 = etnaviv_buffer_init(&ctx->gpu);
	KUNIT_EXPECT_EQ(test, prefetch_t527, (u16)2);
	KUNIT_EXPECT_FALSE(test, cmdbuf_has_load_state(words, prefetch_t527 * 2,
						       VIVS_GL_SRAM_REMAP_ADDRESS,
						       0x00400000U));

	mutex_unlock(&ctx->gpu.lock);
}

static struct kunit_case etnaviv_sunxi_test_cases[] = {
	KUNIT_CASE(test_hwdb_sunxi_npu_entries),
	KUNIT_CASE(test_iommuv2_restore_sec_a733_pdmode),
	KUNIT_CASE(test_iommuv2_restore_sec_t527_pta_mode),
	KUNIT_CASE(test_iommuv2_restore_sec_already_enabled_skips),
	KUNIT_CASE(test_hw_reset_sec_kernel_and_retry),
	KUNIT_CASE(test_start_fe_and_enable_mlcg_a733_vs_t527),
	KUNIT_CASE(test_npu_threaded_irq_and_wait_idle),
	KUNIT_CASE(test_buffer_init_a733_nn_initcmd_vs_t527),
	{}
};

static struct kunit_suite etnaviv_sunxi_test_suite = {
	.name = "etnaviv-sunxi",
	.test_cases = etnaviv_sunxi_test_cases,
};

kunit_test_suite(etnaviv_sunxi_test_suite);

MODULE_AUTHOR("Tim Michals <tcmichals@gmail.com>");
MODULE_DESCRIPTION("KUnit tests for Sunxi NPU support in etnaviv");
MODULE_LICENSE("GPL");
