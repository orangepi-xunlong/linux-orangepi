// SPDX-License-Identifier: GPL-2.0-only
/*
 * Allwinner A733 USB 2.0 PHY driver
 *
 * Copyright (C) 2026 Alastair D'Silva <alastair@d-silva.org>
 */

#include <linux/bits.h>
#include <linux/cleanup.h>
#include <linux/clk.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/phy/phy.h>
#include <linux/platform_device.h>
#include <linux/reset.h>

#define PHY_USB2_ISCR			0x00
#define   FORCE_ID_MASK			GENMASK(15, 14)
#define   FORCE_ID_HOST			BIT(15)
#define   FORCE_ID_DEVICE		GENMASK(15, 14)
#define   FORCE_VBUS_VALID_MASK		GENMASK(13, 12)
#define   FORCE_VBUS_VALID_HIGH		GENMASK(13, 12)

#define PHY_USB2_PHYCTL			0x10
#define   OTGDISABLE			BIT(10)
#define   VBUSVLDEXT			BIT(5)
#define   SIDDQ				BIT(3)

#define PHY_USB2_PHYTUNE		0x18
/* Vendor BSP default USB2 PHY tuning value for A733. */
#define   PHYTUNE_A733_DEFAULT		0x143338d6

struct sun60i_u2phy {
	void __iomem *base;
	struct clk_bulk_data *clks;
	int num_clks;
	struct reset_control *reset;
	struct mutex lock; /* protects mode and initialized state */
	enum phy_mode mode;
	bool initialized;
};

static const char * const sun60i_u2phy_clks[] = {
	"bus",
	"ahb",
};

static void sun60i_u2phy_apply_mode(struct sun60i_u2phy *u2phy)
{
	u32 val;

	val = readl(u2phy->base + PHY_USB2_ISCR);
	val &= ~(FORCE_ID_MASK | FORCE_VBUS_VALID_MASK);

	switch (u2phy->mode) {
	case PHY_MODE_USB_HOST:
		val |= FORCE_ID_HOST | FORCE_VBUS_VALID_HIGH;
		break;
	case PHY_MODE_USB_DEVICE:
		val |= FORCE_ID_DEVICE | FORCE_VBUS_VALID_HIGH;
		break;
	case PHY_MODE_USB_OTG:
	default:
		break;
	}

	writel(val, u2phy->base + PHY_USB2_ISCR);
}

static int sun60i_u2phy_init(struct phy *phy)
{
	struct sun60i_u2phy *u2phy = phy_get_drvdata(phy);
	u32 val;
	int ret;

	guard(mutex)(&u2phy->lock);

	ret = reset_control_deassert(u2phy->reset);
	if (ret)
		return ret;

	ret = clk_bulk_prepare_enable(u2phy->num_clks, u2phy->clks);
	if (ret) {
		reset_control_assert(u2phy->reset);
		return ret;
	}

	sun60i_u2phy_apply_mode(u2phy);

	val = readl(u2phy->base + PHY_USB2_PHYCTL);
	val |= OTGDISABLE | VBUSVLDEXT;
	val &= ~SIDDQ;
	writel(val, u2phy->base + PHY_USB2_PHYCTL);

	writel(PHYTUNE_A733_DEFAULT, u2phy->base + PHY_USB2_PHYTUNE);
	u2phy->initialized = true;

	return 0;
}

static int sun60i_u2phy_exit(struct phy *phy)
{
	struct sun60i_u2phy *u2phy = phy_get_drvdata(phy);
	u32 val;

	guard(mutex)(&u2phy->lock);

	u2phy->initialized = false;

	val = readl(u2phy->base + PHY_USB2_PHYCTL);
	val &= ~(OTGDISABLE | VBUSVLDEXT);
	val |= SIDDQ;
	writel(val, u2phy->base + PHY_USB2_PHYCTL);

	val = readl(u2phy->base + PHY_USB2_ISCR);
	val &= ~(FORCE_ID_MASK | FORCE_VBUS_VALID_MASK);
	writel(val, u2phy->base + PHY_USB2_ISCR);

	clk_bulk_disable_unprepare(u2phy->num_clks, u2phy->clks);
	return reset_control_assert(u2phy->reset);
}

static int sun60i_u2phy_set_mode(struct phy *phy, enum phy_mode mode,
				 int submode)
{
	struct sun60i_u2phy *u2phy = phy_get_drvdata(phy);

	guard(mutex)(&u2phy->lock);

	switch (mode) {
	case PHY_MODE_USB_HOST:
	case PHY_MODE_USB_HOST_LS:
	case PHY_MODE_USB_HOST_FS:
	case PHY_MODE_USB_HOST_HS:
	case PHY_MODE_USB_HOST_SS:
		u2phy->mode = PHY_MODE_USB_HOST;
		break;
	case PHY_MODE_USB_DEVICE:
	case PHY_MODE_USB_DEVICE_LS:
	case PHY_MODE_USB_DEVICE_FS:
	case PHY_MODE_USB_DEVICE_HS:
	case PHY_MODE_USB_DEVICE_SS:
		u2phy->mode = PHY_MODE_USB_DEVICE;
		break;
	case PHY_MODE_USB_OTG:
		u2phy->mode = PHY_MODE_USB_OTG;
		break;
	default:
		return -EINVAL;
	}

	if (u2phy->initialized)
		sun60i_u2phy_apply_mode(u2phy);

	return 0;
}

static const struct phy_ops sun60i_u2phy_ops = {
	.init = sun60i_u2phy_init,
	.exit = sun60i_u2phy_exit,
	.set_mode = sun60i_u2phy_set_mode,
	.owner = THIS_MODULE,
};

static int sun60i_u2phy_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct sun60i_u2phy *u2phy;
	struct phy_provider *phy_provider;
	struct phy *phy;
	int i, ret;

	u2phy = devm_kzalloc(dev, sizeof(*u2phy), GFP_KERNEL);
	if (!u2phy)
		return -ENOMEM;

	ret = devm_mutex_init(dev, &u2phy->lock);
	if (ret)
		return ret;
	u2phy->mode = PHY_MODE_USB_HOST;
	u2phy->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(u2phy->base))
		return PTR_ERR(u2phy->base);

	u2phy->num_clks = ARRAY_SIZE(sun60i_u2phy_clks);
	u2phy->clks = devm_kcalloc(dev, u2phy->num_clks, sizeof(*u2phy->clks),
				   GFP_KERNEL);
	if (!u2phy->clks)
		return -ENOMEM;

	for (i = 0; i < u2phy->num_clks; i++)
		u2phy->clks[i].id = sun60i_u2phy_clks[i];

	ret = devm_clk_bulk_get(dev, u2phy->num_clks, u2phy->clks);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get clocks\n");

	u2phy->reset = devm_reset_control_get_shared(dev, NULL);
	if (IS_ERR(u2phy->reset))
		return dev_err_probe(dev, PTR_ERR(u2phy->reset),
				     "failed to get reset\n");

	phy = devm_phy_create(dev, NULL, &sun60i_u2phy_ops);
	if (IS_ERR(phy))
		return dev_err_probe(dev, PTR_ERR(phy),
				     "failed to create PHY\n");

	phy_set_drvdata(phy, u2phy);

	phy_provider = devm_of_phy_provider_register(dev, of_phy_simple_xlate);
	return PTR_ERR_OR_ZERO(phy_provider);
}

static const struct of_device_id sun60i_u2phy_of_match[] = {
	{ .compatible = "allwinner,sun60i-a733-u2phy" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, sun60i_u2phy_of_match);

static struct platform_driver sun60i_u2phy_driver = {
	.probe = sun60i_u2phy_probe,
	.driver = {
		.name = "sun60i-u2phy",
		.of_match_table = sun60i_u2phy_of_match,
	},
};
module_platform_driver(sun60i_u2phy_driver);

MODULE_DESCRIPTION("Allwinner A733 USB 2.0 PHY driver");
MODULE_AUTHOR("Alastair D'Silva <alastair@d-silva.org>");
MODULE_LICENSE("GPL");
