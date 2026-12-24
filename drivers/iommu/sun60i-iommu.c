// SPDX-License-Identifier: GPL-2.0-only
/*
 * Allwinner A733 second IOMMU bank (VE decoder and display).
 * Page table and register layout based on the Allwinner 6.6 sunxi-iommu-v2
 * driver. Each bank has one translation table and individual master ports.
 */
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/iommu.h>
#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/reset.h>
#include <linux/sizes.h>

#define SUN60I_VERSION			0x000
#define SUN60I_PORT_RESET		0x010
#define SUN60I_ENABLE			0x014
#define SUN60I_AUTO_GATE		0x01c
#define SUN60I_TTB			0x020
#define SUN60I_PREFETCH			0x02c
#define SUN60I_FLUSH			0x030
#define SUN60I_TLB_MODE			0x040
#define SUN60I_TLB_START		0x044
#define SUN60I_TLB_END			0x048
#define SUN60I_TLB_INVALIDATE		0x054
#define SUN60I_PTW_MODE			0x060
#define SUN60I_PTW_START		0x068
#define SUN60I_PTW_INVALIDATE		0x06c
#define SUN60I_PTW_END			0x070
#define SUN60I_IRQ_ENABLE		0x080
#define SUN60I_IRQ_CLEAR		0x084
#define SUN60I_IRQ_STATUS		0x088
#define SUN60I_ERR_L1			0x08c
#define SUN60I_ERR_L2			0x094
#define SUN60I_ERR_L1_STATUS		0x0b0
#define SUN60I_ERR_L2_STATUS		0x0b4
#define SUN60I_WALK_L1			BIT(16)
#define SUN60I_WALK_L2			BIT(17)
#define SUN60I_WALK_PREFETCH		BIT(31)
#define SUN60I_PORT(n)			(0x400 + 0x200 * (n))
#define SUN60I_BYPASS(n)		(SUN60I_PORT(n) + 0x04)
#define SUN60I_PORT_FLUSH(n)		(SUN60I_PORT(n) + 0x18)
#define SUN60I_PORT_IRQ_ENABLE(n)	(SUN60I_PORT(n) + 0x30)
#define SUN60I_PORT_IRQ_CLEAR(n)	(SUN60I_PORT(n) + 0x34)
#define SUN60I_PORT_IRQ_STATUS(n)	(SUN60I_PORT(n) + 0x38)
#define SUN60I_PORT_ERR(n)		(SUN60I_PORT(n) + 0x3c)

#define SUN60I_PORTS			3
#define SUN60I_PORT_MASK		GENMASK(SUN60I_PORTS - 1, 0)
#define SUN60I_ADDR_BITS		34
#define SUN60I_DTE_SHIFT		22
#define SUN60I_PTE_SHIFT		12
#define SUN60I_NUM_DTE			BIT(SUN60I_ADDR_BITS - SUN60I_DTE_SHIFT)
#define SUN60I_NUM_PTE			BIT(SUN60I_DTE_SHIFT - SUN60I_PTE_SHIFT)
#define SUN60I_INDEX(iova)		(((iova) >> SUN60I_PTE_SHIFT) & (SUN60I_NUM_PTE - 1))
#define SUN60I_ADDR_LO			GENMASK(31, 12)
#define SUN60I_ADDR_HI			GENMASK(9, 8)
#define SUN60I_DTE_VALID		BIT(0)
#define SUN60I_PTE_VALID		BIT(1)
#define SUN60I_READ			BIT(2)
#define SUN60I_WRITE			BIT(3)

struct sun60i_iommu {
	struct iommu_device iommu;
	struct device *dev;
	void __iomem *base;
	struct sun60i_domain *domain;
	unsigned long ports;
	/* The DRM mixer and its separate plane device share port 2. */
	unsigned int users[SUN60I_PORTS];
	spinlock_t lock; /* Serializes hardware programming and invalidation. */
};

struct sun60i_table {
	u32 *entries;
	dma_addr_t dma;
};

struct sun60i_domain {
	struct iommu_domain domain;
	struct sun60i_iommu *mmu;
	struct sun60i_table directory;
	struct sun60i_table *tables;
	spinlock_t lock; /* Protects publication of second-level tables. */
};

static struct sun60i_domain *to_sun60i_domain(struct iommu_domain *domain)
{
	return container_of(domain, struct sun60i_domain, domain);
}

static u32 sun60i_encode(phys_addr_t addr)
{
	return (addr & SUN60I_ADDR_LO) |
		FIELD_PREP(SUN60I_ADDR_HI, upper_32_bits(addr));
}

static u32 *sun60i_get_table(struct sun60i_domain *d, unsigned int idx, gfp_t gfp)
{
	struct sun60i_table *table = &d->tables[idx];
	struct device *dev = d->mmu->dev;
	unsigned long flags;
	dma_addr_t dma;
	u32 *new, *entries;

	/* Pairs with publication under the table lock below. */
	entries = smp_load_acquire(&table->entries);
	if (entries)
		return entries;

	new = dma_alloc_coherent(dev, SZ_4K, &dma, gfp);
	if (!new)
		return NULL;

	spin_lock_irqsave(&d->lock, flags);
	entries = table->entries;
	if (!entries) {
		/* Publish a zeroed leaf before making its parent valid. */
		dma_wmb();
		WRITE_ONCE(d->directory.entries[idx],
			   sun60i_encode(dma) | SUN60I_DTE_VALID);
		table->dma = dma;
		/* Readers may now use this leaf without taking d->lock. */
		smp_store_release(&table->entries, new);
		entries = new;
		new = NULL;
	}
	spin_unlock_irqrestore(&d->lock, flags);
	if (new)
		dma_free_coherent(dev, SZ_4K, new, dma);

	return entries;
}

static int sun60i_map_pages(struct iommu_domain *domain, unsigned long iova,
			    phys_addr_t paddr, size_t size, size_t count,
			    int prot, gfp_t gfp, size_t *mapped)
{
	struct sun60i_domain *d = to_sun60i_domain(domain);
	unsigned int off = SUN60I_INDEX(iova);
	u32 attr = SUN60I_PTE_VALID;
	u32 *pte;
	size_t i;

	if (size != SZ_4K || iova >> SUN60I_ADDR_BITS ||
	    paddr >> SUN60I_ADDR_BITS || !(prot & (IOMMU_READ | IOMMU_WRITE)))
		return -EINVAL;

	count = min_t(size_t, count, SUN60I_NUM_PTE - off);
	if (paddr + count * SZ_4K > BIT_ULL(SUN60I_ADDR_BITS))
		return -ERANGE;

	pte = sun60i_get_table(d, iova >> SUN60I_DTE_SHIFT, gfp);
	if (!pte)
		return -ENOMEM;

	if (prot & IOMMU_READ)
		attr |= SUN60I_READ;
	if (prot & IOMMU_WRITE)
		attr |= SUN60I_WRITE;

	for (i = 0; i < count; i++) {
		if (READ_ONCE(pte[off + i]) & SUN60I_PTE_VALID)
			break;
		WRITE_ONCE(pte[off + i], sun60i_encode(paddr) | attr);
		paddr += SZ_4K;
	}
	*mapped = i * SZ_4K;
	return i == count ? 0 : -EEXIST;
}

static size_t sun60i_unmap_pages(struct iommu_domain *domain, unsigned long iova,
				 size_t size, size_t count,
				 struct iommu_iotlb_gather *gather)
{
	struct sun60i_domain *d = to_sun60i_domain(domain);
	unsigned int off = SUN60I_INDEX(iova);
	u32 *pte;
	size_t i;

	if (size != SZ_4K || iova >> SUN60I_ADDR_BITS)
		return 0;
	/* Pairs with table publication in sun60i_get_table(). */
	pte = smp_load_acquire(&d->tables[iova >> SUN60I_DTE_SHIFT].entries);
	if (!pte)
		return 0;
	count = min_t(size_t, count, SUN60I_NUM_PTE - off);
	for (i = 0; i < count; i++) {
		if (!(READ_ONCE(pte[off + i]) & SUN60I_PTE_VALID))
			break;
		WRITE_ONCE(pte[off + i], 0);
	}
	if (i)
		iommu_iotlb_gather_add_range(gather, iova, i * SZ_4K);
	return i * SZ_4K;
}

static phys_addr_t sun60i_iova_to_phys(struct iommu_domain *domain, dma_addr_t iova)
{
	struct sun60i_domain *d = to_sun60i_domain(domain);
	u32 *pte, val;

	if (iova >> SUN60I_ADDR_BITS)
		return 0;
	/* Pairs with table publication in sun60i_get_table(). */
	pte = smp_load_acquire(&d->tables[iova >> SUN60I_DTE_SHIFT].entries);
	if (!pte)
		return 0;
	val = READ_ONCE(pte[SUN60I_INDEX(iova)]);
	if (!(val & SUN60I_PTE_VALID))
		return 0;
	return ((phys_addr_t)FIELD_GET(SUN60I_ADDR_HI, val) << 32) |
		(val & SUN60I_ADDR_LO) | (iova & (SZ_4K - 1));
}

static void sun60i_invalidate_locked(struct sun60i_iommu *mmu, u64 start, u64 end)
{
	void __iomem *base = mmu->base;

	lockdep_assert_held(&mmu->lock);

	/* The walk cache is indexed in 4 MiB regions. Cover prefetch too. */
	end = min_t(u64, end + 8 * SZ_4K, DMA_BIT_MASK(SUN60I_ADDR_BITS));
	writel(start >> SUN60I_PTE_SHIFT, base + SUN60I_TLB_START);
	writel(end >> SUN60I_PTE_SHIFT, base + SUN60I_TLB_END);
	writel(1, base + SUN60I_TLB_INVALIDATE);
	udelay(10);
	writel(0, base + SUN60I_TLB_INVALIDATE);
	writel(start >> SUN60I_DTE_SHIFT, base + SUN60I_PTW_START);
	writel(end >> SUN60I_DTE_SHIFT, base + SUN60I_PTW_END);
	writel(1, base + SUN60I_PTW_INVALIDATE);
	udelay(10);
	writel(0, base + SUN60I_PTW_INVALIDATE);
}

static void sun60i_invalidate(struct sun60i_domain *d, u64 start, u64 end)
{
	struct sun60i_iommu *mmu = d->mmu;
	unsigned long flags;

	spin_lock_irqsave(&mmu->lock, flags);
	if (mmu->domain == d)
		sun60i_invalidate_locked(mmu, start, end);
	spin_unlock_irqrestore(&mmu->lock, flags);
}

static int sun60i_sync_map(struct iommu_domain *domain, unsigned long iova,
			   size_t size)
{
	sun60i_invalidate(to_sun60i_domain(domain), iova, iova + size - 1);
	return 0;
}

static void sun60i_sync(struct iommu_domain *domain, struct iommu_iotlb_gather *gather)
{
	if (gather->start <= gather->end)
		sun60i_invalidate(to_sun60i_domain(domain), gather->start, gather->end);
}

static void sun60i_flush_all(struct iommu_domain *domain)
{
	sun60i_invalidate(to_sun60i_domain(domain), 0, DMA_BIT_MASK(SUN60I_ADDR_BITS));
}

static struct iommu_domain *sun60i_domain_alloc(struct device *dev)
{
	struct sun60i_iommu *mmu = dev_iommu_priv_get(dev);
	struct sun60i_domain *d;

	d = kzalloc_obj(*d);
	if (!d)
		return ERR_PTR(-ENOMEM);
	d->tables = kvcalloc(SUN60I_NUM_DTE, sizeof(*d->tables), GFP_KERNEL);
	if (!d->tables)
		goto free_domain;
	d->directory.entries = dma_alloc_coherent(mmu->dev, SZ_16K, &d->directory.dma,
						   GFP_KERNEL);
	if (!d->directory.entries)
		goto free_tables;
	spin_lock_init(&d->lock);
	d->mmu = mmu;
	d->domain.pgsize_bitmap = SZ_4K;
	d->domain.geometry.aperture_end = DMA_BIT_MASK(SUN60I_ADDR_BITS);
	d->domain.geometry.force_aperture = true;
	return &d->domain;

free_tables:
	kvfree(d->tables);
free_domain:
	kfree(d);
	return ERR_PTR(-ENOMEM);
}

static void sun60i_domain_free(struct iommu_domain *domain)
{
	struct sun60i_domain *d = to_sun60i_domain(domain);
	struct device *dev = d->mmu->dev;
	unsigned int i;

	for (i = 0; i < SUN60I_NUM_DTE; i++) {
		struct sun60i_table *t = &d->tables[i];

		if (t->entries)
			dma_free_coherent(dev, SZ_4K, t->entries, t->dma);
	}
	dma_free_coherent(dev, SZ_16K, d->directory.entries, d->directory.dma);
	kvfree(d->tables);
	kfree(d);
}

static void sun60i_program(struct sun60i_iommu *mmu, unsigned long ports)
{
	void __iomem *base = mmu->base;
	unsigned int i;

	writel(mmu->domain->directory.dma >> 14, base + SUN60I_TTB);
	writel(0x3007f, base + SUN60I_PREFETCH);
	writel(1, base + SUN60I_TLB_MODE);
	writel(1, base + SUN60I_PTW_MODE);
	writel(3, base + SUN60I_IRQ_ENABLE);
	writel(3, base + SUN60I_FLUSH);
	for_each_set_bit(i, &ports, SUN60I_PORTS) {
		writel(1, base + SUN60I_PORT_FLUSH(i));
		writel(1, base + SUN60I_PORT_IRQ_ENABLE(i));
	}
	udelay(10);
	writel(0, base + SUN60I_FLUSH);
	writel(0x7fff0003, base + SUN60I_AUTO_GATE);
	writel(1, base + SUN60I_ENABLE);
}

static int sun60i_attach(struct iommu_domain *domain, struct device *dev,
			 struct iommu_domain *old)
{
	struct sun60i_iommu *mmu = dev_iommu_priv_get(dev);
	struct iommu_fwspec *fwspec = dev_iommu_fwspec_get(dev);
	struct sun60i_domain *d = to_sun60i_domain(domain);
	unsigned long flags, ports = 0;
	unsigned int i;
	int ret = 0;

	if (domain == old)
		return 0;
	if (d->mmu != mmu)
		return -EINVAL;

	for (i = 0; i < fwspec->num_ids; i++)
		ports |= BIT(fwspec->ids[i]);

	spin_lock_irqsave(&mmu->lock, flags);
	if (mmu->domain && mmu->domain != d) {
		ret = -EBUSY;
		goto out;
	}
	if (!mmu->domain) {
		if (readl(mmu->base + SUN60I_ENABLE) & 1) {
			ret = -EBUSY;
			goto out;
		}
		for (i = 0; i < SUN60I_PORTS; i++)
			writel(1, mmu->base + SUN60I_BYPASS(i));
		mmu->domain = d;
		sun60i_program(mmu, ports);
		if (!(readl(mmu->base + SUN60I_ENABLE) & 1)) {
			mmu->domain = NULL;
			ret = -EIO;
			goto out;
		}
	}
	for_each_set_bit(i, &ports, SUN60I_PORTS) {
		if (mmu->users[i]++)
			continue;
		writel(1, mmu->base + SUN60I_PORT_FLUSH(i));
		writel(1, mmu->base + SUN60I_PORT_IRQ_ENABLE(i));
		writel(0, mmu->base + SUN60I_BYPASS(i));
	}
	mmu->ports |= ports;
out:
	spin_unlock_irqrestore(&mmu->lock, flags);
	return ret;
}

static int sun60i_identity_attach(struct iommu_domain *domain, struct device *dev,
				  struct iommu_domain *old)
{
	struct sun60i_iommu *mmu = dev_iommu_priv_get(dev);
	struct iommu_fwspec *fwspec = dev_iommu_fwspec_get(dev);
	unsigned long flags;
	unsigned int i;

	spin_lock_irqsave(&mmu->lock, flags);
	for (i = 0; i < fwspec->num_ids; i++) {
		u32 id = fwspec->ids[i];

		if (!old || old == domain || !mmu->users[id] || --mmu->users[id])
			continue;
		writel(1, mmu->base + SUN60I_BYPASS(id));
		writel(0, mmu->base + SUN60I_PORT_IRQ_ENABLE(id));
		mmu->ports &= ~BIT(id);
	}

	if (!mmu->ports && mmu->domain) {
		writel(0, mmu->base + SUN60I_IRQ_ENABLE);
		writel(0, mmu->base + SUN60I_ENABLE);
		mmu->domain = NULL;
	}
	spin_unlock_irqrestore(&mmu->lock, flags);
	return 0;
}

static struct iommu_domain sun60i_identity_domain = {
	.type = IOMMU_DOMAIN_IDENTITY,
	.ops = &(const struct iommu_domain_ops) {
		.attach_dev = sun60i_identity_attach,
	},
};

static struct iommu_device *sun60i_probe_device(struct device *dev)
{
	struct sun60i_iommu *mmu = dev_iommu_priv_get(dev);

	if (!mmu)
		return ERR_PTR(-ENODEV);
	return &mmu->iommu;
}

static int sun60i_of_xlate(struct device *dev, const struct of_phandle_args *args)
{
	struct platform_device *pdev;
	struct sun60i_iommu *mmu;
	u32 id = args->args[0];

	if (args->args_count != 1 || id >= SUN60I_PORTS)
		return -EINVAL;
	pdev = of_find_device_by_node(args->np);
	if (!pdev)
		return -ENODEV;
	mmu = platform_get_drvdata(pdev);
	put_device(&pdev->dev);
	if (!mmu)
		return -EPROBE_DEFER;
	dev_iommu_priv_set(dev, mmu);
	return iommu_fwspec_add_ids(dev, &id, 1);
}

static const struct iommu_ops sun60i_ops = {
	.owner = THIS_MODULE,
	.identity_domain = &sun60i_identity_domain,
	.release_domain = &sun60i_identity_domain,
	.device_group = generic_single_device_group,
	.domain_alloc_paging = sun60i_domain_alloc,
	.probe_device = sun60i_probe_device,
	.of_xlate = sun60i_of_xlate,
	.default_domain_ops = &(const struct iommu_domain_ops) {
		.attach_dev = sun60i_attach,
		.map_pages = sun60i_map_pages,
		.unmap_pages = sun60i_unmap_pages,
		.iova_to_phys = sun60i_iova_to_phys,
		.iotlb_sync_map = sun60i_sync_map,
		.iotlb_sync = sun60i_sync,
		.flush_iotlb_all = sun60i_flush_all,
		.free = sun60i_domain_free,
	},
};

static u64 sun60i_fault_addr(void __iomem *base, u32 reg)
{
	u32 low = readl(base + reg);
	u32 high = readl(base + reg + 4);

	return ((u64)high << 32) | low;
}

static u32 sun60i_walk_fault(struct sun60i_iommu *mmu, unsigned int level,
			     u32 addr_reg, u32 status_reg)
{
	u32 status = readl(mmu->base + status_reg);
	u64 addr = sun60i_fault_addr(mmu->base, addr_reg);
	bool mapped;

	if (addr <= DMA_BIT_MASK(SUN60I_ADDR_BITS))
		sun60i_invalidate_locked(mmu, addr, addr);
	if (status & SUN60I_WALK_PREFETCH)
		return 0;

	mapped = mmu->domain && sun60i_iova_to_phys(&mmu->domain->domain, addr);
	dev_err_ratelimited(mmu->dev,
			    "L%u walk fault at %#llx, ports %#x, mapped %d\n",
			    level, addr, (u32)(status & SUN60I_PORT_MASK), mapped);
	return status & SUN60I_PORT_MASK;
}

static irqreturn_t sun60i_irq(int irq, void *data)
{
	struct sun60i_iommu *mmu = data;
	void __iomem *base = mmu->base;
	unsigned long flags, ports;
	u32 pending, clear = 0;
	unsigned int i;

	spin_lock_irqsave(&mmu->lock, flags);
	pending = readl(base + SUN60I_IRQ_STATUS);
	if (!pending) {
		spin_unlock_irqrestore(&mmu->lock, flags);
		return IRQ_NONE;
	}
	ports = pending & SUN60I_PORT_MASK;
	if (pending & SUN60I_WALK_L1) {
		ports |= sun60i_walk_fault(mmu, 1, SUN60I_ERR_L1, SUN60I_ERR_L1_STATUS);
		clear |= BIT(0);
	}
	if (pending & SUN60I_WALK_L2) {
		ports |= sun60i_walk_fault(mmu, 2, SUN60I_ERR_L2, SUN60I_ERR_L2_STATUS);
		clear |= BIT(1);
	}
	if (clear)
		writel(clear, base + SUN60I_IRQ_CLEAR);

	for_each_set_bit(i, &ports, SUN60I_PORTS) {
		if (pending & BIT(i)) {
			u64 addr = sun60i_fault_addr(base, SUN60I_PORT_ERR(i));

			if (addr <= DMA_BIT_MASK(SUN60I_ADDR_BITS))
				sun60i_invalidate_locked(mmu, addr, addr);
			dev_err_ratelimited(mmu->dev, "port %u fault at %#llx\n", i, addr);
		}
		writel(1, base + SUN60I_PORT_IRQ_CLEAR(i));
	}

	/* Acknowledge the fault and release requests held by the affected ports. */
	ports &= mmu->ports;
	if (ports) {
		u32 reset = readl(base + SUN60I_PORT_RESET);

		writel(reset & ~(u32)ports, base + SUN60I_PORT_RESET);
		writel(reset, base + SUN60I_PORT_RESET);
	}
	spin_unlock_irqrestore(&mmu->lock, flags);

	return IRQ_HANDLED;
}

static void sun60i_pd_detach(void *data)
{
	struct device *pd = data;

	pm_runtime_put_sync(pd);
	dev_pm_domain_detach(pd, true);
}

static int sun60i_pd_attach(struct device *dev, const char *name)
{
	struct device *pd;
	int ret;

	pd = dev_pm_domain_attach_by_name(dev, name);
	if (IS_ERR_OR_NULL(pd))
		return pd ? PTR_ERR(pd) : -ENODEV;
	ret = pm_runtime_resume_and_get(pd);
	if (ret < 0) {
		dev_pm_domain_detach(pd, true);
		return ret;
	}
	return devm_add_action_or_reset(dev, sun60i_pd_detach, pd);
}

static void sun60i_reset(void *data)
{
	reset_control_assert(data);
}

static int sun60i_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct clk_bulk_data *clks;
	struct reset_control *rst;
	struct sun60i_iommu *mmu;
	int irq, ret;

	mmu = devm_kzalloc(dev, sizeof(*mmu), GFP_KERNEL);
	if (!mmu)
		return -ENOMEM;
	mmu->dev = dev;
	spin_lock_init(&mmu->lock);
	mmu->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(mmu->base))
		return PTR_ERR(mmu->base);

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(SUN60I_ADDR_BITS));
	if (ret)
		return ret;

	/* The micro-TLBs lose state when their masters are powered down. */
	ret = sun60i_pd_attach(dev, "ve");
	if (ret)
		return dev_err_probe(dev, ret, "cannot power VE translation ports\n");
	ret = sun60i_pd_attach(dev, "de");
	if (ret)
		return dev_err_probe(dev, ret, "cannot power DE translation port\n");
	rst = devm_reset_control_array_get_shared(dev);
	if (IS_ERR(rst))
		return dev_err_probe(dev, PTR_ERR(rst), "cannot get resets\n");
	ret = reset_control_deassert(rst);
	if (ret)
		return dev_err_probe(dev, ret, "cannot release resets\n");
	ret = devm_add_action_or_reset(dev, sun60i_reset, rst);
	if (ret)
		return ret;

	/* The port registers are downstream of the VE and DE bus gates. */
	ret = devm_clk_bulk_get_all_enabled(dev, &clks);
	if (ret < 0)
		return dev_err_probe(dev, ret, "cannot enable clocks\n");
	if (readl(mmu->base + SUN60I_VERSION) != 0x16)
		return dev_err_probe(dev, -ENODEV, "unexpected IOMMU revision\n");

	ret = devm_request_irq(dev, irq, sun60i_irq, 0, dev_name(dev), mmu);
	if (ret)
		return ret;

	platform_set_drvdata(pdev, mmu);
	ret = iommu_device_sysfs_add(&mmu->iommu, dev, NULL, "%s", dev_name(dev));
	if (ret)
		return ret;
	ret = iommu_device_register(&mmu->iommu, &sun60i_ops, dev);
	if (ret)
		iommu_device_sysfs_remove(&mmu->iommu);
	return ret;
}

static int sun60i_resume(struct device *dev)
{
	struct sun60i_iommu *mmu = dev_get_drvdata(dev);
	unsigned long flags;
	unsigned int i;

	spin_lock_irqsave(&mmu->lock, flags);
	if (mmu->domain) {
		sun60i_program(mmu, mmu->ports);
		for (i = 0; i < SUN60I_PORTS; i++)
			writel(!test_bit(i, &mmu->ports), mmu->base + SUN60I_BYPASS(i));
	}
	spin_unlock_irqrestore(&mmu->lock, flags);
	return 0;
}

static const struct dev_pm_ops sun60i_pm = {
	NOIRQ_SYSTEM_SLEEP_PM_OPS(NULL, sun60i_resume)
};

static void sun60i_remove(struct platform_device *pdev)
{
	struct sun60i_iommu *mmu = platform_get_drvdata(pdev);

	iommu_device_unregister(&mmu->iommu);
	iommu_device_sysfs_remove(&mmu->iommu);
}

static const struct of_device_id sun60i_match[] = {
	{ .compatible = "allwinner,sun60i-a733-iommu1" },
	{ }
};
MODULE_DEVICE_TABLE(of, sun60i_match);

static struct platform_driver sun60i_driver = {
	.probe = sun60i_probe,
	.remove = sun60i_remove,
	.driver = {
		.name = "sun60i-iommu",
		.of_match_table = sun60i_match,
		.pm = pm_sleep_ptr(&sun60i_pm),
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(sun60i_driver);

MODULE_DESCRIPTION("Allwinner A733 video IOMMU");
MODULE_LICENSE("GPL");
