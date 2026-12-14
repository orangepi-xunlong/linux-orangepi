// SPDX-License-Identifier: GPL-2.0-only
/*
 * A733 per-cluster CPU PLLs. Register layout and LFM programming based on
 * Allwinner's sun60iw2 CPUPLL and NKMP drivers (Linux 6.6 BSP).
 * Firmware configures the muxes and owns the backup and DSU PLLs.
 */

#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#define PLL_CTRL	0x00
#define PLL_PAT0	0x04
#define PLL_PAT1	0x08
#define PLL_LFM		0x18
#define CPU_CLK		0x1c

#define PLL_N		GENMASK(15, 8)
#define PLL_UPDATE	BIT(26)
#define PLL_LOCK	BIT(28)
#define CPU_P		GENMASK(17, 16)
#define CPU_MUX		GENMASK(26, 24)
#define CPU_MUX_PLL	3

struct a733_cpupll {
	struct clk_hw hw;
	void __iomem *base;
	u32 max_n;
};

static unsigned long a733_cpupll_recalc(struct clk_hw *hw, unsigned long parent)
{
	struct a733_cpupll *pll = container_of(hw, struct a733_cpupll, hw);
	u32 n = FIELD_GET(PLL_N, readl(pll->base + PLL_CTRL));
	u32 p = FIELD_GET(CPU_P, readl(pll->base + CPU_CLK));

	return (parent * n) >> p;
}

/* Only the 26 MHz reference has a matching board voltage table. */
static int a733_cpupll_factors(struct a733_cpupll *pll, unsigned long parent,
			      unsigned long rate, u32 *n, u32 *p)
{
	if (parent != 26000000 || rate < parent * 26 / 8 ||
	    rate > parent * pll->max_n)
		return -EINVAL;

	for (*p = 0; *p <= FIELD_MAX(CPU_P); (*p)++) {
		*n = (rate << *p) / parent;
		if (*n >= 26 && *n <= pll->max_n)
			return 0;
	}

	return -EINVAL;
}

static int a733_cpupll_determine(struct clk_hw *hw, struct clk_rate_request *req)
{
	struct a733_cpupll *pll = container_of(hw, struct a733_cpupll, hw);
	u32 n, p;
	int ret;

	ret = a733_cpupll_factors(pll, req->best_parent_rate, req->rate, &n, &p);
	if (ret)
		return ret;
	req->rate = (req->best_parent_rate * n) >> p;

	return 0;
}

static int a733_cpupll_update(void __iomem *base, u32 ctrl)
{
	u32 v;

	writel(ctrl, base + PLL_CTRL);
	writel(ctrl | PLL_UPDATE, base + PLL_CTRL);
	return readl_poll_timeout(base + PLL_CTRL, v,
				  !(v & PLL_UPDATE) && (v & PLL_LOCK), 2, 10000);
}

static int a733_cpupll_set(struct clk_hw *hw, unsigned long rate,
			   unsigned long parent)
{
	struct a733_cpupll *pll = container_of(hw, struct a733_cpupll, hw);
	void __iomem *base = pll->base;
	u32 n, p, old_p, old, mux, next;
	int ret;

	ret = a733_cpupll_factors(pll, parent, rate, &n, &p);
	if (ret || ((parent * n) >> p) != rate)
		return -EINVAL;

	mux = readl(base + CPU_CLK);
	old = readl(base + PLL_CTRL);
	if (FIELD_GET(CPU_MUX, mux) != CPU_MUX_PLL || (old & PLL_UPDATE))
		return -EBUSY;

	/* Increase the postdivider first or decrease it last to avoid overshoot. */
	old_p = FIELD_GET(CPU_P, mux);
	next = (mux & ~CPU_P) | FIELD_PREP(CPU_P, p);
	if (p > old_p)
		writel(next, base + CPU_CLK);

	ret = a733_cpupll_update(base, (old & ~PLL_N) | FIELD_PREP(PLL_N, n));
	if (ret) {
		if (!a733_cpupll_update(base, old))
			writel(mux, base + CPU_CLK);
		return ret;
	}
	if (p < old_p)
		writel(next, base + CPU_CLK);

	return 0;
}

static const struct clk_ops a733_cpupll_ops = {
	.recalc_rate = a733_cpupll_recalc,
	.determine_rate = a733_cpupll_determine,
	.set_rate = a733_cpupll_set,
};

static int a733_cpupll_probe(struct platform_device *pdev)
{
	static const char * const names[] = { "cpu-l", "cpu-b" };
	const struct clk_parent_data parent = { .index = 0 };
	struct device *dev = &pdev->dev;
	struct clk_hw_onecell_data *data;
	void __iomem *regs;
	struct clk *osc;
	int i, ret;

	osc = devm_clk_get(dev, NULL);
	if (IS_ERR(osc))
		return dev_err_probe(dev, PTR_ERR(osc), "missing reference clock\n");
	if (clk_get_rate(osc) != 26000000)
		return dev_err_probe(dev, -EINVAL, "unsupported reference clock\n");

	regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(regs))
		return PTR_ERR(regs);

	data = devm_kzalloc(dev, struct_size(data, hws, ARRAY_SIZE(names)), GFP_KERNEL);
	if (!data)
		return -ENOMEM;
	data->num = ARRAY_SIZE(names);

	for (i = 0; i < data->num; i++) {
		struct clk_init_data init = {
			.name = names[i],
			.ops = &a733_cpupll_ops,
			.flags = CLK_GET_RATE_NOCACHE | CLK_IS_CRITICAL,
			.parent_data = &parent,
			.num_parents = 1,
		};
		void __iomem *base = regs + (i + 1) * 0x1000;
		struct a733_cpupll *pll;
		u32 v;

		if (FIELD_GET(CPU_MUX, readl(base + CPU_CLK)) != CPU_MUX_PLL ||
		    !(readl(base + PLL_CTRL) & PLL_LOCK))
			return dev_err_probe(dev, -EINVAL, "%s PLL not selected or locked\n",
					     names[i]);

		pll = devm_kzalloc(dev, sizeof(*pll), GFP_KERNEL);
		if (!pll)
			return -ENOMEM;

		/* Enable the vendor's triangular linear frequency ramp. */
		writel(readl(base + PLL_PAT0) | BIT(29) | BIT(30), base + PLL_PAT0);
		writel(readl(base + PLL_PAT1) | BIT(31), base + PLL_PAT1);
		v = readl(base + PLL_LFM);
		writel((v & ~BIT(0)) | BIT(31) | BIT(8), base + PLL_LFM);

		pll->base = base;
		pll->max_n = i ? 86 : 84;
		pll->hw.init = &init;
		ret = devm_clk_hw_register(dev, &pll->hw);
		if (ret)
			return dev_err_probe(dev, ret, "cannot register %s\n", names[i]);
		data->hws[i] = &pll->hw;
	}

	return devm_of_clk_add_hw_provider(dev, of_clk_hw_onecell_get, data);
}

static const struct of_device_id a733_cpupll_match[] = {
	{ .compatible = "allwinner,sun60i-a733-cpupll" },
	{ }
};

MODULE_DEVICE_TABLE(of, a733_cpupll_match);

static struct platform_driver a733_cpupll_driver = {
	.probe = a733_cpupll_probe,
	.driver = {
		.name = "sun60i-a733-cpupll",
		.of_match_table = a733_cpupll_match,
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(a733_cpupll_driver);

MODULE_DESCRIPTION("Allwinner A733 CPU cluster PLLs");
MODULE_LICENSE("GPL");
