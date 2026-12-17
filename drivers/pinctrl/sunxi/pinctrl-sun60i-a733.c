// SPDX-License-Identifier: GPL-2.0
/*
 * Allwinner A733 SoC pinctrl driver.
 *
 * Copyright (C) 2025 Arm Ltd.
 */

#include <linux/delay.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/of_regulator.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/pinctrl/pinctrl.h>

#include "pinctrl-sunxi.h"

static const u8 a733_nr_bank_pins[SUNXI_PINCTRL_MAX_BANKS] =
/*	  PA  PB  PC  PD  PE  PF  PG  PH  PI  PJ  PK */
	{  0, 11, 17, 24, 16,  7, 15, 20, 17, 28, 26 };

static const u8 a733_irq_bank_muxes[SUNXI_PINCTRL_MAX_BANKS] =
/*	  PA  PB  PC  PD  PE  PF  PG  PH  PI  PJ  PK */
	{  0, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14};

/* Maps from the interrupts in the DT to the GPIO banks. */
static const unsigned int a733_irq_bank_map[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };

static struct sunxi_pinctrl_desc a733_pinctrl_data = {
	.irq_banks = ARRAY_SIZE(a733_irq_bank_map),
	.irq_bank_map = a733_irq_bank_map,
	.io_bias_cfg_variant = BIAS_VOLTAGE_PIO_POW_AUTO,
};

/*
 * PF is supplied by an on-chip switch between the board's 1.8 V and
 * 3.3 V rails. Never change the shared PMIC rails to change SD VQMMC.
 */
#define A733_PF_SELECT		0x70
#define A733_PF_STATUS		0x48
#define A733_PF_3V3		BIT(0)
#define A733_PF_SENSE		BIT(10)

struct a733_pf_switch {
	void __iomem *base;
	bool inverted;
};

static int a733_pf_get_sel(struct regulator_dev *rdev)
{
	struct a733_pf_switch *pf = rdev_get_drvdata(rdev);

	return !!(readl(pf->base + A733_PF_SELECT) & A733_PF_3V3);
}

static int a733_pf_set_sel(struct regulator_dev *rdev, unsigned int sel)
{
	struct a733_pf_switch *pf = rdev_get_drvdata(rdev);
	u32 old = readl(pf->base + A733_PF_SELECT);
	u32 mask = (sel ^ pf->inverted) ? A733_PF_SENSE : 0;
	u32 val;
	int ret;

	if (sel > 1)
		return -EINVAL;

	writel((old & ~A733_PF_3V3) | sel, pf->base + A733_PF_SELECT);
	ret = readl_poll_timeout(pf->base + A733_PF_STATUS, val,
				 (val & A733_PF_SENSE) == mask, 100, 10000);
	udelay(10);
	if (ret || (readl(pf->base + A733_PF_STATUS) & A733_PF_SENSE) != mask) {
		writel(old, pf->base + A733_PF_SELECT);
		dev_err(&rdev->dev, "PF signal supply did not settle\n");
		return -EIO;
	}

	return 0;
}

static const unsigned int a733_pf_voltages[] = { 1800000, 3300000 };

static const struct regulator_ops a733_pf_ops = {
	.get_voltage_sel = a733_pf_get_sel,
	.set_voltage_sel = a733_pf_set_sel,
	.list_voltage = regulator_list_voltage_table,
	.map_voltage = regulator_map_voltage_ascend,
};

static const struct regulator_desc a733_pf_desc = {
	.name = "a733-pf-io",
	.type = REGULATOR_VOLTAGE,
	.owner = THIS_MODULE,
	.ops = &a733_pf_ops,
	.volt_table = a733_pf_voltages,
	.n_voltages = ARRAY_SIZE(a733_pf_voltages),
};

static int a733_pinctrl_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct regulator_config cfg = { .dev = dev };
	struct a733_pf_switch *pf;
	struct sunxi_pinctrl *pctl;
	struct regulator_dev *rdev;
	struct device_node *np;
	int ret;

	ret = sunxi_pinctrl_dt_table_init(pdev, a733_nr_bank_pins,
					 a733_irq_bank_muxes, &a733_pinctrl_data,
					 SUNXI_PINCTRL_NCAT3_REG_LAYOUT);
	if (ret)
		return ret;

	np = of_get_child_by_name(dev->of_node, "regulator-pf");
	if (!np)
		return 0;

	pf = devm_kzalloc(dev, sizeof(*pf), GFP_KERNEL);
	if (!pf) {
		of_node_put(np);
		return -ENOMEM;
	}
	pctl = platform_get_drvdata(pdev);
	pf->base = pctl->membase;
	/* The detector polarity changed on B silicon. Sample the settled
	 * bootloader selection before the first voltage switch.
	 */
	pf->inverted = !!(readl(pf->base + A733_PF_SELECT) & A733_PF_3V3) ^
		       !!(readl(pf->base + A733_PF_STATUS) & A733_PF_SENSE);
	cfg.driver_data = pf;
	cfg.of_node = np;
	cfg.init_data = of_get_regulator_init_data(dev, np, &a733_pf_desc);
	rdev = devm_regulator_register(dev, &a733_pf_desc, &cfg);
	of_node_put(np);
	return PTR_ERR_OR_ZERO(rdev);
}

static const struct of_device_id a733_pinctrl_match[] = {
	{ .compatible = "allwinner,sun60i-a733-pinctrl", },
	{}
};

static struct platform_driver a733_pinctrl_driver = {
	.probe	= a733_pinctrl_probe,
	.driver	= {
		.name		= "sun60i-a733-pinctrl",
		.of_match_table	= a733_pinctrl_match,
	},
};
builtin_platform_driver(a733_pinctrl_driver);
