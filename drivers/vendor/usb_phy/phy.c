// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025 HiSilicon (Shanghai) Technologies Co., Ltd.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 * 
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * 
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see
 * <https://www.gnu.org/licenses/>.
 */

#define DRVNAME    "ups-phy"
#define pr_fmt(fmt) DRVNAME ": " fmt

#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/phy/phy.h>
#include <linux/platform_device.h>
#ifdef CONFIG_PROC_FS
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#endif
#include <linux/delay.h>
#include <linux/version.h>

#include "phy.h"
#include "proc.h"

static struct phy *ups_phy_xlate(struct device *dev,
	struct of_phandle_args *args)
{
	struct phy *phy = dev_get_drvdata(dev);

	if (IS_ERR_OR_NULL(phy)) {
		ups_phy_err("phy address is error or null\n");
		return ERR_PTR(-ENODEV);
	}

	return phy;
}

static void set_dev_args(struct ups_phy_priv *priv, struct device *dev)
{
	const struct of_device_id *match = NULL;

	match = of_match_device(dev->driver->of_match_table, dev);
	if (match != NULL) {
		priv->ups_phy_ops = (struct ups_phy_ops*)(match->data);
	}
}

static void ups_phy_get_clk(struct device *dev, struct ups_phy_priv *priv)
{
	priv->phy_clk1 = devm_clk_get(dev, "phy-clk1");
	if (IS_ERR(priv->phy_clk1)) {
		ups_phy_dbg("no phy_clk1.\n");
	}

	priv->phy_clk2 = devm_clk_get(dev, "phy-clk2");
	if (IS_ERR(priv->phy_clk2)) {
		ups_phy_dbg("no phy_clk2.\n");
	}

	priv->phy_clk3 = devm_clk_get(dev, "phy-clk3");
	if (IS_ERR(priv->phy_clk3)) {
		ups_phy_dbg("no phy_clk3.\n");
	}
}

static int ups_phy_set_priv(struct platform_device *pdev,
	struct ups_phy_priv *priv)
{
	int ret;
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node;

	priv->phy_clk = devm_clk_get(dev, "phy-clk");
	if (IS_ERR(priv->phy_clk)) {
		ups_phy_err("get phy_clk failed.\n");
		return PTR_ERR(priv->phy_clk);
	}

	ups_phy_get_clk(dev, priv);

	priv->phy_base = of_iomap(np, PHY_BASE_NODE_IDX);
	if (IS_ERR_OR_NULL(priv->phy_base)) {
		ups_phy_err("phy_base ioremap failed.\n");
		goto fail;
	}

	priv->peri_base = of_iomap(np, PERI_BASE_NODE_IDX);
	if (IS_ERR_OR_NULL(priv->peri_base)) {
		ups_phy_err("peri_base ioremap failed.\n");
		goto fail;
	}

	priv->u2phy_trim_otp = of_iomap(np, TRIM_OTP_NODE_IDX);
	if (IS_ERR_OR_NULL(priv->u2phy_trim_otp))
		ups_phy_dbg("don't get u32phy trim otp.\n");

	ret = of_property_read_s32(np, "otp-phy-trim-bitshift", &priv->otp_phy_trim_bitshift);
	if (ret != 0) {
		priv->otp_phy_trim_bitshift = 0;
	}

	ret = of_property_read_variable_u32_array(np, U2PHY_TRIM_NAME,
		priv->u2phy_trim, 0, TRIM_NUM_MAX);
	if (ret != 0)
		ups_phy_dbg("don't get u2phy trim\n");

	priv->name = of_get_property(dev->of_node, "phy-name", NULL);
	if (priv->name == NULL)
		priv->name = "none";

	priv->force_5g = of_property_read_bool(np, "force-5G");

	priv->ssc = of_property_read_bool(dev->of_node, "spread-spectrum-clocking");

	set_dev_args(priv, dev);

	return 0;

fail:
	if (priv->phy_base != NULL) {
		iounmap(priv->phy_base);
		priv->phy_base = NULL;
	}

	return -1;
}

static void ups_get_port_map(struct phy *phy, struct ups_phy_priv *priv)
{
	/* save the port map to phy.attrs.bus_width, so that the
	 * controller can get it, such as wing ahci */
	if (priv->ups_phy_ops->ups_phy_get_port_map == NULL)
		return;

	priv->port_map = priv->ups_phy_ops->ups_phy_get_port_map(priv);
	phy_set_bus_width(phy, priv->port_map);
}

static int ups_phy_probe(struct platform_device *pdev)
{
	int ret = -1;
	struct phy *phy;
	struct phy_provider *phy_provider;
	struct ups_phy_priv *priv;

	priv = devm_kzalloc(&pdev->dev, sizeof(*priv), GFP_KERNEL);
	if (priv == NULL) {
		ups_phy_err("failed dev_kzalloc\n");
		return -ENOMEM;
	}

	ret = ups_phy_set_priv(pdev, priv);
	if (ret != 0)
		goto fail;

	phy = devm_phy_create(&pdev->dev, NULL, &priv->ups_phy_ops->phy_ops);
	if (IS_ERR(phy)) {
		ups_phy_err("failed to create PHY, %ld\n", PTR_ERR(phy));
		goto fail;
	}

	ups_get_port_map(phy, priv);

	phy_set_drvdata(phy, priv);
	dev_set_drvdata(&pdev->dev, phy);

	phy_provider = devm_of_phy_provider_register(&pdev->dev, ups_phy_xlate);
	if (IS_ERR(phy_provider)) {
		ups_phy_err("failed to register phy provider, %ld\n",
			PTR_ERR(phy_provider));
		goto fail;
	}

	ups_phy_proc_init(priv);

	return 0;
fail:
	if (priv->phy_base != NULL) {
		iounmap(priv->phy_base);
		priv->phy_base = NULL;
	}

	if (priv->peri_base != NULL) {
		iounmap(priv->peri_base);
		priv->peri_base = NULL;
	}

	if (priv->u2phy_trim_otp != NULL) {
		iounmap(priv->u2phy_trim_otp);
		priv->u2phy_trim_otp = NULL;
	}

	return -1;
}

static int __exit ups_phy_platform_remove(struct platform_device *pdev)
{
	struct ups_phy_priv *priv = platform_get_drvdata(pdev);

	if (priv->phy_base != NULL) {
		iounmap(priv->phy_base);
		priv->phy_base = NULL;
	}

	if (priv->peri_base != NULL) {
		iounmap(priv->peri_base);
		priv->peri_base = NULL;
	}

	if (priv->u2phy_trim_otp != NULL) {
		iounmap(priv->u2phy_trim_otp);
		priv->u2phy_trim_otp = NULL;
	}

	ups_phy_proc_deinit();

	return 0;
}

#define UPS_PHY_MAX_NUM 30

static struct platform_driver g_ups_phy_driver = {
	.probe = ups_phy_probe,
	.remove = __exit_p(ups_phy_platform_remove),
	.driver = {
		.name = DRVNAME,
		.owner = THIS_MODULE,
	}
};

static struct of_device_id g_ups_phy_of_match[UPS_PHY_MAX_NUM] = { 0 };

static void ups_phy_set_match_table(void)
{
	int i;
	int cur = 0;
	int total_num = 0;
	int phy_num;
	struct of_device_id *id = NULL;

#ifdef CONFIG_WING_UPS_XVP_PHY
	id = ups_xvp_get_of_device_id(&phy_num);
	for (i = 0; i < phy_num && cur < UPS_PHY_MAX_NUM; i++) {
		g_ups_phy_of_match[cur++] = id[i];
	}
	total_num += phy_num;
#endif

#ifdef CONFIG_WING_UPS_NANO_PHY
	id = ups_nano_phy_get_of_device_id(&phy_num);
	for (i = 0; i < phy_num && cur < UPS_PHY_MAX_NUM; i++) {
		g_ups_phy_of_match[cur++] = id[i];
	}
	total_num += phy_num;
#endif

#ifdef CONFIG_WING_UPS_MISSILE_PHY
	id = ups_missile_phy_get_of_device_id(&phy_num);
	for (i = 0; i < phy_num && cur < UPS_PHY_MAX_NUM; i++) {
		g_ups_phy_of_match[cur++] = id[i];
	}
	total_num += phy_num;
#endif

	if (total_num >= UPS_PHY_MAX_NUM)
		ups_phy_err("total phy count too big, check it\n");

	g_ups_phy_driver.driver.of_match_table = g_ups_phy_of_match;
}

static int __init ups_phy_module_init(void)
{
	ups_phy_info("registered new ups phy driver\n");

	ups_phy_set_match_table();

	return platform_driver_register(&g_ups_phy_driver);
}
subsys_initcall(ups_phy_module_init);

static void __exit ups_phy_module_exit(void)
{
	platform_driver_unregister(&g_ups_phy_driver);
}
module_exit(ups_phy_module_exit);

MODULE_AUTHOR("Wing");
MODULE_DESCRIPTION("Wing UPS PHY driver");
MODULE_LICENSE("GPL v2");
