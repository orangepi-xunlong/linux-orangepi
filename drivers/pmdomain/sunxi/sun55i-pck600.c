// SPDX-License-Identifier: GPL-2.0-only
/*
 * Allwinner PCK-600 power domain support
 *
 * Copyright (c) 2025 Chen-Yu Tsai <wens@csie.org>
 *
 * The hardware is likely based on the Arm PCK-600 IP, since some of
 * the registers match Arm's documents, with additional delay controls
 * that are in registers listed as reserved.
 *
 * Documents include:
 * - "Arm CoreLink PCK-600 Power Control Kit" TRM
 * - "Arm Power Policy Unit" architecture specification (DEN0051E)
 */

#include <linux/auxiliary_bus.h>
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/container_of.h>
#include <linux/device.h>
#include <linux/dev_printk.h>
#include <linux/err.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/reset.h>
#include <linux/slab.h>
#include <linux/string_choices.h>

#include <dt-bindings/power/allwinner,sun60i-a733-pck-600.h>

#define PPU_PWPR    0x0
#define PPU_PWSR    0x8
#define PPU_PWCR    0x20
#define PPU_DCDR0   0x170
#define PPU_DCDR1   0x174

/* shared definition for PPU_PWPR and PPU_PWSR */
#define PPU_PWR_STATUS	GENMASK(3, 0)
#define PPU_POWER_MODE_ON	0x8
#define PPU_POWER_MODE_OFF	0x0

#define PPU_REG_SIZE	0x1000

struct sunxi_pck600_pd_desc {
	const char *name;
	unsigned int flags;
	const char *clock_name;
	bool software_control;
};

struct sunxi_pck600_desc {
	const struct sunxi_pck600_pd_desc *pd_descs;
	unsigned int num_domains;
	u32 managed_domains;
	u32 logic_power_switch0_delay_offset;
	u32 logic_power_switch1_delay_offset;
	u32 off2on_delay_offset;
	u32 device_ctrl0_delay;
	u32 device_ctrl1_delay;
	u32 logic_power_switch0_delay;
	u32 logic_power_switch1_delay;
	u32 off2on_delay;
	bool has_rst_clk;
	bool has_gpu_core;
};

struct sunxi_pck600_pd {
	struct generic_pm_domain genpd;
	struct sunxi_pck600 *pck;
	void __iomem *base;
	struct clk *clk;
	bool clk_enabled;
	bool software_control;
};

struct sunxi_pck600 {
	struct device *dev;
	struct genpd_onecell_data genpd_data;
	struct sunxi_pck600_pd pds[];
};

#define to_sunxi_pd(gpd) container_of(gpd, struct sunxi_pck600_pd, genpd)

static int sunxi_pck600_pd_set_power(struct sunxi_pck600_pd *pd, bool on)
{
	struct sunxi_pck600 *pck = pd->pck;
	struct generic_pm_domain *genpd = &pd->genpd;
	int ret;
	u32 val, reg;

	val = on ? PPU_POWER_MODE_ON : PPU_POWER_MODE_OFF;

	reg = readl(pd->base + PPU_PWPR);
	FIELD_MODIFY(PPU_PWR_STATUS, &reg, val);
	writel(reg, pd->base + PPU_PWPR);

	/* push write out to hardware */
	reg = readl(pd->base + PPU_PWPR);

	ret = readl_poll_timeout_atomic(pd->base + PPU_PWSR, reg,
					FIELD_GET(PPU_PWR_STATUS, reg) == val,
					0, 10000);
	if (ret)
		dev_err(pck->dev, "failed to turn domain \"%s\" %s: %d\n",
			genpd->name, str_on_off(on), ret);

	return ret;
}

static int sunxi_pck600_power_on(struct generic_pm_domain *domain)
{
	struct sunxi_pck600_pd *pd = to_sunxi_pd(domain);
	u32 state, reg;
	int ret;

	ret = clk_prepare_enable(pd->clk);
	if (ret)
		return ret;
	pd->clk_enabled = true;

	if (pd->software_control) {
		/*
		 * A733 GPU_CORE cannot complete its device handshake while the
		 * GPU is held in reset. Use software-controlled transitions, as
		 * in the vendor driver. Settle the current static power state
		 * before disabling the hardware inputs (DEN0051E, section 5.2.8).
		 */
		state = readl(pd->base + PPU_PWSR) & PPU_PWR_STATUS;
		if (state != PPU_POWER_MODE_OFF && state != PPU_POWER_MODE_ON) {
			ret = -EINVAL;
			goto disable_clk;
		}
		writel(state, pd->base + PPU_PWPR);
		ret = readl_poll_timeout_atomic(pd->base + PPU_PWSR, reg,
					       (reg & PPU_PWR_STATUS) == state,
					       0, 10000);
		if (ret)
			goto disable_clk;
		writel(0, pd->base + PPU_PWCR);
	}

	ret = sunxi_pck600_pd_set_power(pd, true);
	if (!ret)
		return 0;

disable_clk:
	clk_disable_unprepare(pd->clk);
	pd->clk_enabled = false;
	return ret;
}

static int sunxi_pck600_power_off(struct generic_pm_domain *domain)
{
	struct sunxi_pck600_pd *pd = to_sunxi_pd(domain);
	int ret;

	ret = sunxi_pck600_pd_set_power(pd, false);
	if (!ret) {
		clk_disable_unprepare(pd->clk);
		pd->clk_enabled = false;
	}

	return ret;
}

static void sunxi_pck600_pd_setup(struct sunxi_pck600_pd *pd,
				  const struct sunxi_pck600_desc *desc)
{
	writel(desc->device_ctrl0_delay, pd->base + PPU_DCDR0);
	writel(desc->device_ctrl1_delay, pd->base + PPU_DCDR1);
	writel(desc->logic_power_switch0_delay,
	       pd->base + desc->logic_power_switch0_delay_offset);
	writel(desc->logic_power_switch1_delay,
	       pd->base + desc->logic_power_switch1_delay_offset);
	writel(desc->off2on_delay, pd->base + desc->off2on_delay_offset);
}

static int sunxi_pck600_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const struct sunxi_pck600_desc *desc;
	struct genpd_onecell_data *genpds;
	struct sunxi_pck600 *pck;
	struct reset_control *rst;
	struct clk *clk;
	void __iomem *base;
	bool gpu_linked = false;
	int i, ret;

	desc = of_device_get_match_data(dev);

	pck = devm_kzalloc(dev, struct_size(pck, pds, desc->num_domains), GFP_KERNEL);
	if (!pck)
		return -ENOMEM;

	pck->dev = &pdev->dev;
	platform_set_drvdata(pdev, pck);

	genpds = &pck->genpd_data;
	genpds->num_domains = desc->num_domains;
	genpds->domains = devm_kcalloc(dev, desc->num_domains,
				       sizeof(*genpds->domains), GFP_KERNEL);
	if (!genpds->domains)
		return -ENOMEM;

	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);

	if (desc->has_rst_clk) {
		rst = devm_reset_control_get_exclusive_released(dev, NULL);
		if (IS_ERR(rst))
			return dev_err_probe(dev, PTR_ERR(rst), "failed to get reset control\n");
	}

	clk = devm_clk_get_enabled(dev, NULL);
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "failed to get clock\n");

	for (i = 0; i < desc->num_domains; i++) {
		struct sunxi_pck600_pd *pd = &pck->pds[i];
		const struct sunxi_pck600_pd_desc *pd_desc = &desc->pd_descs[i];
		bool is_off;

		if (!(desc->managed_domains & BIT(i)))
			continue;

		if (pd_desc->clock_name) {
			pd->clk = devm_clk_get_optional(dev, pd_desc->clock_name);
			if (IS_ERR(pd->clk)) {
				ret = dev_err_probe(dev, PTR_ERR(pd->clk),
						    "failed to get %s clock\n",
						    pd_desc->clock_name);
				goto err_remove_pds;
			}
			/* Older DTs do not describe the GPU_CORE clock dependency. */
			if (!pd->clk)
				continue;
		}

		pd->pck = pck;
		pd->genpd.name = pd_desc->name;
		pd->genpd.power_off = sunxi_pck600_power_off;
		pd->genpd.power_on = sunxi_pck600_power_on;
		pd->genpd.flags = pd_desc->flags;
		pd->base = base + PPU_REG_SIZE * i;
		pd->software_control = pd_desc->software_control;
		is_off = FIELD_GET(PPU_PWR_STATUS, readl(pd->base + PPU_PWSR)) !=
			 PPU_POWER_MODE_ON;

		sunxi_pck600_pd_setup(pd, desc);
		if (!is_off && pd->clk) {
			ret = sunxi_pck600_power_on(&pd->genpd);
			if (ret)
				goto err_remove_pds;
		}
		ret = pm_genpd_init(&pd->genpd, NULL, is_off);
		if (ret) {
			dev_err_probe(dev, ret, "failed to initialize power domain\n");
			goto err_remove_pds;
		}

		genpds->domains[i] = &pd->genpd;
	}

	if (desc->has_gpu_core && genpds->domains[PD_GPU_CORE]) {
		ret = pm_genpd_add_subdomain(genpds->domains[PD_GPU_TOP],
					    genpds->domains[PD_GPU_CORE]);
		if (ret)
			goto err_remove_pds;
		gpu_linked = true;
	}

	ret = of_genpd_add_provider_onecell(dev_of_node(dev), genpds);
	if (ret) {
		dev_err_probe(dev, ret, "failed to add PD provider\n");
		goto err_remove_link;
	}

	if (IS_ENABLED(CONFIG_POWER_SEQUENCING_SUN60I_GPU) && gpu_linked &&
	    !devm_auxiliary_device_create(dev, "pwrseq-gpu",
					 genpds->domains[PD_GPU_CORE])) {
		ret = -ENOMEM;
		of_genpd_del_provider(dev_of_node(dev));
		goto err_remove_link;
	}

	return 0;

err_remove_link:
	if (gpu_linked)
		pm_genpd_remove_subdomain(genpds->domains[PD_GPU_TOP],
					 genpds->domains[PD_GPU_CORE]);
err_remove_pds:
	for (i = min(i, (int)desc->num_domains - 1); i >= 0; i--) {
		if (genpds->domains[i])
			pm_genpd_remove(genpds->domains[i]);
		if (pck->pds[i].clk_enabled)
			clk_disable_unprepare(pck->pds[i].clk);
	}

	return ret;
}

static const struct sunxi_pck600_pd_desc sun55i_a523_pck600_pds[] = {
	{ "VE", }, { "GPU", }, { "VI", }, { "VO0", }, { "VO1", },
	{ "DE", }, { "NAND", }, { "PCIE", },
};

static const struct sunxi_pck600_desc sun55i_a523_pck600_desc = {
	.pd_descs = sun55i_a523_pck600_pds,
	.num_domains = ARRAY_SIZE(sun55i_a523_pck600_pds),
	.managed_domains = GENMASK(7, 0),
	.logic_power_switch0_delay_offset = 0xc00,
	.logic_power_switch1_delay_offset = 0xc04,
	.off2on_delay_offset = 0xc10,
	.device_ctrl0_delay = 0xffffff,
	.device_ctrl1_delay = 0xffff,
	.logic_power_switch0_delay = 0x8080808,
	.logic_power_switch1_delay = 0x808,
	.off2on_delay = 0x8,
	.has_rst_clk = true,
};

static const struct sunxi_pck600_pd_desc sun60i_a733_pck600_pds[] = {
	{ "VI", }, { "DE_SYS", }, { "VE_DEC", }, { "VE_ENC", }, { "NPU", },
	{ "GPU_TOP", },
	{ .name = "GPU_CORE", .clock_name = "gpu-core", .software_control = true },
	{ "PCIE", }, { "USB2", }, { "VO", }, { "VO1", },
};

static const struct sunxi_pck600_desc sun60i_a733_pck600_desc = {
	.pd_descs = sun60i_a733_pck600_pds,
	.num_domains = ARRAY_SIZE(sun60i_a733_pck600_pds),
	/* Keep unused domains under firmware ownership during bring-up. */
	.managed_domains = BIT(PD_DE_SYS) | BIT(PD_VO) | BIT(PD_VO1) |
			   BIT(PD_VE_DEC) | BIT(PD_VE_ENC) |
			   BIT(PD_GPU_TOP) | BIT(PD_GPU_CORE) |
			   BIT(PD_PCIE) | BIT(PD_USB2) | BIT(PD_NPU),
	.logic_power_switch0_delay_offset = 0xc00,
	.logic_power_switch1_delay_offset = 0xc04,
	.off2on_delay_offset = 0xc10,
	.device_ctrl0_delay = 0x1f1f1f,
	.device_ctrl1_delay = 0x1f1f,
	.logic_power_switch0_delay = 0x8080808,
	.logic_power_switch1_delay = 0x808,
	.off2on_delay = 0x8,
	.has_rst_clk = false,
	.has_gpu_core = true,
};

static const struct of_device_id sunxi_pck600_of_match[] = {
	{
		.compatible	= "allwinner,sun55i-a523-pck-600",
		.data		= &sun55i_a523_pck600_desc,
	},
	{
		.compatible	= "allwinner,sun60i-a733-pck-600",
		.data		= &sun60i_a733_pck600_desc,
	},
	{}
};
MODULE_DEVICE_TABLE(of, sunxi_pck600_of_match);

static struct platform_driver sunxi_pck600_driver = {
	.probe = sunxi_pck600_probe,
	.driver = {
		.name   = "sunxi-pck-600",
		.of_match_table = sunxi_pck600_of_match,
		/* Power domains cannot be removed if in use. */
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(sunxi_pck600_driver);

MODULE_DESCRIPTION("Allwinner PCK-600 power domain driver");
MODULE_AUTHOR("Chen-Yu Tsai <wens@csie.org>");
MODULE_LICENSE("GPL");
