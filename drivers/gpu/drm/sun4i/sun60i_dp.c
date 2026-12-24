// SPDX-License-Identifier: GPL-2.0-only
/* Allwinner A733 integration for the Trilinear DisplayPort transmitter. */

#include <linux/component.h>
#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>

#include <drm/bridge/trilinear_dp.h>
#include <drm/drm_bridge.h>
#include <drm/drm_bridge_connector.h>
#include <drm/drm_of.h>
#include <drm/drm_simple_kms_helper.h>

#define SUN60I_DP_LINK_CLK_CFG	0x00
#define SUN60I_DP_VID_CLK_CFG	0x04
#define SUN60I_DP_PAD_CFG	0x18
#define SUN60I_DP_AUX_CTRL	0x1e00
#define SUN60I_DP_AUX_TX	BIT(9)

struct sun60i_dp {
	void __iomem *pad;
	struct regmap *serdes;
	struct dptx_dev *dptx;
	struct drm_encoder encoder;
};

static void sun60i_dp_host_config(void *priv)
{
	struct sun60i_dp *dp = priv;

	writel(1, dp->pad + SUN60I_DP_LINK_CLK_CFG);
	writel(1, dp->pad + SUN60I_DP_VID_CLK_CFG);
	writel(1, dp->pad + SUN60I_DP_PAD_CFG);
}

static int sun60i_dp_aux_set_tx(void *priv, bool tx)
{
	struct sun60i_dp *dp = priv;

	return regmap_update_bits(dp->serdes, SUN60I_DP_AUX_CTRL,
				  SUN60I_DP_AUX_TX, tx ? SUN60I_DP_AUX_TX : 0);
}

static const struct dptx_plat_data sun60i_dp_config = {
	.host_config = sun60i_dp_host_config,
	.aux_set_tx = sun60i_dp_aux_set_tx,
	.aux_clock_mhz = 200,
	.oob_hpd = true,
	.audio = true,
	/* The A733 Combo PHY checks the PLL and power state in configure. */
	.phy_ready_in_configure = true,
	.num_stream_clks = 1,
	.max_bw_code = DP_LINK_BW_5_4,
};

static int sun60i_dp_bind(struct device *dev, struct device *master, void *data)
{
	struct sun60i_dp *dp = dev_get_drvdata(dev);
	struct drm_encoder *encoder = &dp->encoder;
	struct drm_device *drm = data;
	struct drm_connector *connector;
	struct drm_bridge *bridge;
	int ret;

	encoder->possible_crtcs = drm_of_find_possible_crtcs(drm, dev->of_node);
	if (!encoder->possible_crtcs)
		return -EPROBE_DEFER;

	bridge = of_drm_find_and_get_bridge(dev->of_node);
	if (!bridge)
		return -EPROBE_DEFER;

	ret = drm_simple_encoder_init(drm, encoder, DRM_MODE_ENCODER_TMDS);
	if (ret)
		goto put_bridge;

	ret = drm_bridge_attach(encoder, bridge, NULL, DRM_BRIDGE_ATTACH_NO_CONNECTOR);
	if (ret)
		goto cleanup_encoder;

	connector = drm_bridge_connector_init(drm, encoder);
	if (IS_ERR(connector)) {
		ret = PTR_ERR(connector);
		goto cleanup_encoder;
	}

	ret = drm_connector_attach_encoder(connector, encoder);
	if (!ret)
		goto put_bridge;

cleanup_encoder:
	drm_encoder_cleanup(encoder);
put_bridge:
	drm_bridge_put(bridge);
	return ret;
}

static void sun60i_dp_unbind(struct device *dev, struct device *master, void *data)
{
	struct sun60i_dp *dp = dev_get_drvdata(dev);

	drm_encoder_cleanup(&dp->encoder);
}

static const struct component_ops sun60i_dp_component_ops = {
	.bind = sun60i_dp_bind,
	.unbind = sun60i_dp_unbind,
};

static int sun60i_dp_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct sun60i_dp *dp;
	int ret;

	dp = devm_kzalloc(dev, sizeof(*dp), GFP_KERNEL);
	if (!dp)
		return -ENOMEM;

	dp->pad = devm_platform_ioremap_resource_byname(pdev, "pad");
	if (IS_ERR(dp->pad))
		return PTR_ERR(dp->pad);

	dp->serdes = syscon_regmap_lookup_by_phandle(dev->of_node, "allwinner,serdes-syscon");
	if (IS_ERR(dp->serdes))
		return dev_err_probe(dev, PTR_ERR(dp->serdes), "failed to get SerDes syscon\n");

	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;
	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0)
		return ret;

	dp->dptx = trilinear_dptx_probe(dev, &sun60i_dp_config, dp);
	if (IS_ERR(dp->dptx)) {
		ret = PTR_ERR(dp->dptx);
		goto put_pm;
	}

	platform_set_drvdata(pdev, dp);
	ret = component_add(dev, &sun60i_dp_component_ops);
	if (!ret)
		return 0;

	trilinear_dptx_remove(dp->dptx);
put_pm:
	pm_runtime_put_sync(dev);
	return ret;
}

static void sun60i_dp_remove(struct platform_device *pdev)
{
	struct sun60i_dp *dp = platform_get_drvdata(pdev);

	component_del(&pdev->dev, &sun60i_dp_component_ops);
	trilinear_dptx_remove(dp->dptx);
	pm_runtime_put_sync(&pdev->dev);
}

static void sun60i_dp_shutdown(struct platform_device *pdev)
{
	struct sun60i_dp *dp = platform_get_drvdata(pdev);

	trilinear_dptx_shutdown(dp->dptx);
}

static int sun60i_dp_suspend(struct device *dev)
{
	struct sun60i_dp *dp = dev_get_drvdata(dev);

	return trilinear_dptx_suspend(dp->dptx);
}

static int sun60i_dp_resume(struct device *dev)
{
	struct sun60i_dp *dp = dev_get_drvdata(dev);

	return trilinear_dptx_resume(dp->dptx);
}

static DEFINE_SIMPLE_DEV_PM_OPS(sun60i_dp_pm_ops, sun60i_dp_suspend, sun60i_dp_resume);

static const struct of_device_id sun60i_dp_of_match[] = {
	{ .compatible = "allwinner,sun60i-a733-dp" },
	{ }
};
MODULE_DEVICE_TABLE(of, sun60i_dp_of_match);

static struct platform_driver sun60i_dp_driver = {
	.probe = sun60i_dp_probe,
	.remove = sun60i_dp_remove,
	.shutdown = sun60i_dp_shutdown,
	.driver = {
		.name = "sun60i-dp",
		.of_match_table = sun60i_dp_of_match,
		.pm = pm_sleep_ptr(&sun60i_dp_pm_ops),
	},
};
module_platform_driver(sun60i_dp_driver);

MODULE_DESCRIPTION("Allwinner A733 DisplayPort transmitter");
MODULE_LICENSE("GPL");
