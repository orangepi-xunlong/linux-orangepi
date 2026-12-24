// SPDX-License-Identifier: GPL-2.0+
/* Copyright (c) 2018 Jernej Skrabec <jernej.skrabec@siol.net> */


#include <linux/bitfield.h>
#include <linux/component.h>
#include <linux/device.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_graph.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>

#include <dt-bindings/clock/sun8i-tcon-top.h>

#include "sun8i_tcon_top.h"

#define SUN60I_TOP_CLK_SEL		0x0c
#define SUN60I_TOP_CLK_LCD1_DISPLL	BIT(1)
#define SUN60I_TOP_CLK_PHY1_DISPLL	BIT(5)
#define SUN60I_TOP_DSI1_GATE		BIT(17)
#define SUN60I_TOP_TV1_GATE		21
#define SUN60I_TOP_TV1_DP_CLK		BIT(5)
#define SUN60I_TOP_DP_I2S4		BIT(15)

struct sun8i_tcon_top_quirks {
	bool has_tcon_tv1;
	bool has_dsi;
	/*
	 * DE-to-TCON routing is handled in DE3.5 TOP; pre-route TCON_TV0
	 * to HDMI and clear TVE mode in TCON_TOP_TCON_TV_SETUP_REG.
	 */
	bool no_de_mux;
	bool lcd_only;
};

static bool sun8i_tcon_top_node_is_tcon_top(struct device_node *node)
{
	return !!of_match_node(sun8i_tcon_top_of_table, node);
}

static unsigned int sun8i_tcon_top_get_tcon_map(struct device_node *node)
{
	static const u32 out_ports[] = {
		TCON_TOP_MIXER0_OUT_PORT,
		TCON_TOP_MIXER1_OUT_PORT,
	};
	unsigned int i, map = 0;

	for (i = 0; i < ARRAY_SIZE(out_ports); i++) {
		struct device_node *port;

		port = of_graph_get_port_by_id(node, out_ports[i]);
		if (!port)
			continue;

		for_each_of_graph_port_endpoint(port, ep) {
			struct of_endpoint endpoint;

			if (of_graph_parse_endpoint(ep, &endpoint))
				continue;

			if (endpoint.id < TCON_TOP_PORT_TCON_NUM)
				map |= BIT(endpoint.id);
		}

		of_node_put(port);
	}

	return map;
}

static unsigned int sun8i_tcon_top_park_index(struct sun8i_tcon_top *tcon_top,
					      int tcon)
{
	unsigned int candidates;

	candidates = tcon_top->tcon_map & ~BIT(tcon);
	if (!candidates)
		candidates = GENMASK(TCON_TOP_PORT_TCON_NUM - 1, 0) & ~BIT(tcon);

	return ffs(candidates) - 1;
}

int sun8i_tcon_top_set_hdmi_src(struct device *dev, int tcon)
{
	struct sun8i_tcon_top *tcon_top = dev_get_drvdata(dev);
	unsigned long flags;
	u32 val;

	if (!sun8i_tcon_top_node_is_tcon_top(dev->of_node)) {
		dev_err(dev, "Device is not TCON TOP!\n");
		return -EINVAL;
	}

	if (tcon < 2 || tcon > 3) {
		dev_err(dev, "TCON index must be 2 or 3!\n");
		return -EINVAL;
	}

	spin_lock_irqsave(&tcon_top->reg_lock, flags);

	val = readl(tcon_top->regs + TCON_TOP_GATE_SRC_REG);
	val &= ~TCON_TOP_HDMI_SRC_MSK;
	val |= FIELD_PREP(TCON_TOP_HDMI_SRC_MSK, tcon - 1);
	writel(val, tcon_top->regs + TCON_TOP_GATE_SRC_REG);

	spin_unlock_irqrestore(&tcon_top->reg_lock, flags);

	return 0;
}
EXPORT_SYMBOL(sun8i_tcon_top_set_hdmi_src);

int sun8i_tcon_top_de_config(struct device *dev, int mixer, int tcon)
{
	struct sun8i_tcon_top *tcon_top = dev_get_drvdata(dev);
	u32 mixer_msk, other_msk;
	unsigned long flags;
	u32 reg;

	if (!sun8i_tcon_top_node_is_tcon_top(dev->of_node)) {
		dev_err(dev, "Device is not TCON TOP!\n");
		return -EINVAL;
	}

	if (tcon_top->no_de_mux)
		return 0;

	if (mixer > 1) {
		dev_err(dev, "Mixer index is too high!\n");
		return -EINVAL;
	}

	if (tcon < 0 || tcon >= TCON_TOP_PORT_TCON_NUM) {
		dev_err(dev, "TCON index is invalid!\n");
		return -EINVAL;
	}

	mixer_msk = mixer ? TCON_TOP_PORT_DE1_MSK : TCON_TOP_PORT_DE0_MSK;
	other_msk = mixer ? TCON_TOP_PORT_DE0_MSK : TCON_TOP_PORT_DE1_MSK;

	spin_lock_irqsave(&tcon_top->reg_lock, flags);

	reg = readl(tcon_top->regs + TCON_TOP_PORT_SEL_REG);

	reg &= ~mixer_msk;
	reg |= field_prep(mixer_msk, tcon);

	if (field_get(other_msk, reg) == tcon) {
		reg &= ~other_msk;
		reg |= field_prep(other_msk,
				  sun8i_tcon_top_park_index(tcon_top, tcon));
	}

	writel(reg, tcon_top->regs + TCON_TOP_PORT_SEL_REG);

	spin_unlock_irqrestore(&tcon_top->reg_lock, flags);

	return 0;
}
EXPORT_SYMBOL(sun8i_tcon_top_de_config);


static struct clk_hw *sun8i_tcon_top_register_gate(struct device *dev,
						   const char *parent,
						   void __iomem *regs,
						   spinlock_t *lock,
						   u8 bit, int name_index)
{
	const char *clk_name, *parent_name;
	int ret, index;

	index = of_property_match_string(dev->of_node, "clock-names", parent);
	if (index < 0)
		return ERR_PTR(index);

	parent_name = of_clk_get_parent_name(dev->of_node, index);

	ret = of_property_read_string_index(dev->of_node,
					    "clock-output-names", name_index,
					    &clk_name);
	if (ret)
		return ERR_PTR(ret);

	return clk_hw_register_gate(dev, clk_name, parent_name,
				    CLK_SET_RATE_PARENT,
				    regs + TCON_TOP_GATE_SRC_REG,
				    bit, 0, lock);
};

static int sun8i_tcon_top_bind(struct device *dev, struct device *master,
			       void *data)
{
	struct platform_device *pdev = to_platform_device(dev);
	struct clk_hw_onecell_data *clk_data;
	struct sun8i_tcon_top *tcon_top;
	const struct sun8i_tcon_top_quirks *quirks;
	void __iomem *regs;
	bool a733_dp;
	int ret, i;

	quirks = of_device_get_match_data(&pdev->dev);
	a733_dp = quirks->no_de_mux && !quirks->lcd_only &&
		  of_property_match_string(dev->of_node, "clock-names", "tcon-tv1") >= 0;

	tcon_top = devm_kzalloc(dev, sizeof(*tcon_top), GFP_KERNEL);
	if (!tcon_top)
		return -ENOMEM;

	clk_data = devm_kzalloc(dev, struct_size(clk_data, hws, CLK_NUM),
				GFP_KERNEL);
	if (!clk_data)
		return -ENOMEM;
	clk_data->num = CLK_NUM;
	tcon_top->clk_data = clk_data;
	tcon_top->tcon_map = sun8i_tcon_top_get_tcon_map(dev->of_node);
	tcon_top->no_de_mux = quirks->no_de_mux;

	spin_lock_init(&tcon_top->reg_lock);

	tcon_top->rst = devm_reset_control_array_get_exclusive(dev);
	if (IS_ERR(tcon_top->rst)) {
		dev_err(dev, "Couldn't get our reset line\n");
		return PTR_ERR(tcon_top->rst);
	}

	tcon_top->bus = devm_clk_get(dev, "bus");
	if (IS_ERR(tcon_top->bus)) {
		dev_err(dev, "Couldn't get the bus clock\n");
		return PTR_ERR(tcon_top->bus);
	}

	tcon_top->ahb = devm_clk_get_optional(dev, "ahb");
	if (IS_ERR(tcon_top->ahb))
		return PTR_ERR(tcon_top->ahb);

	regs = devm_platform_ioremap_resource(pdev, 0);
	tcon_top->regs = regs;
	if (IS_ERR(regs))
		return PTR_ERR(regs);

	pm_runtime_enable(dev);
	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0)
		goto err_pm_disable;

	ret = reset_control_deassert(tcon_top->rst);
	if (ret) {
		dev_err(dev, "Could not deassert ctrl reset control\n");
		goto err_pm_put;
	}

	ret = clk_prepare_enable(tcon_top->ahb);
	if (ret) {
		dev_err(dev, "Could not enable ahb clock\n");
		goto err_assert_reset;
	}

	ret = clk_prepare_enable(tcon_top->bus);
	if (ret) {
		dev_err(dev, "Could not enable bus clock\n");
		goto err_disable_ahb;
	}

	/* VO0 LCD1 and DSI1 must share the D-PHY PLL. */
	if (quirks->lcd_only) {
		u32 val = readl(regs + SUN60I_TOP_CLK_SEL);

		val |= SUN60I_TOP_CLK_LCD1_DISPLL | SUN60I_TOP_CLK_PHY1_DISPLL;
		writel(val, regs + SUN60I_TOP_CLK_SEL);
		val = readl(regs + TCON_TOP_GATE_SRC_REG);
		writel(val | SUN60I_TOP_DSI1_GATE, regs + TCON_TOP_GATE_SRC_REG);
		dev_set_drvdata(dev, tcon_top);
		return 0;
	}

	if (quirks->no_de_mux) {
		u32 setup = readl(regs + TCON_TOP_TCON_TV_SETUP_REG);

		setup &= ~TCON_TOP_TV_SETUP_TVE_MODE;
		if (a733_dp)
			setup |= SUN60I_TOP_TV1_DP_CLK | SUN60I_TOP_DP_I2S4;
		writel(setup, regs + TCON_TOP_TCON_TV_SETUP_REG);
		/* Route TCON_TV0 as HDMI source so DW-HDMI bus access works */
		writel(FIELD_PREP(TCON_TOP_HDMI_SRC_MSK, 1),
		       regs + TCON_TOP_GATE_SRC_REG);
	} else {
		writel(0, regs + TCON_TOP_PORT_SEL_REG);
		writel(0, regs + TCON_TOP_GATE_SRC_REG);
	}

	/*
	 * TCON TOP has two muxes, which select parent clock for each TCON TV
	 * channel clock. Parent could be either TCON TV or TVE clock. For now
	 * we leave this fixed to TCON TV, since TVE driver for R40 is not yet
	 * implemented. Once it is, graph needs to be traversed to determine
	 * if TVE is active on each TCON TV. If it is, mux should be switched
	 * to TVE clock parent.
	 */
	i = 0;
	clk_data->hws[CLK_TCON_TOP_TV0] =
		sun8i_tcon_top_register_gate(dev, "tcon-tv0", regs,
					     &tcon_top->reg_lock,
					     TCON_TOP_TCON_TV0_GATE, i++);

	if (quirks->has_tcon_tv1 || a733_dp) {
		u8 gate = a733_dp ? SUN60I_TOP_TV1_GATE : TCON_TOP_TCON_TV1_GATE;

		clk_data->hws[CLK_TCON_TOP_TV1] =
			sun8i_tcon_top_register_gate(dev, "tcon-tv1", regs,
						     &tcon_top->reg_lock, gate, i++);
	}

	if (quirks->has_dsi)
		clk_data->hws[CLK_TCON_TOP_DSI] =
			sun8i_tcon_top_register_gate(dev, "dsi", regs,
						     &tcon_top->reg_lock,
						     TCON_TOP_TCON_DSI_GATE, i++);

	for (i = 0; i < CLK_NUM; i++)
		if (IS_ERR(clk_data->hws[i])) {
			ret = PTR_ERR(clk_data->hws[i]);
			goto err_unregister_gates;
		}

	ret = of_clk_add_hw_provider(dev->of_node, of_clk_hw_onecell_get,
				     clk_data);
	if (ret)
		goto err_unregister_gates;

	dev_set_drvdata(dev, tcon_top);

	return 0;

err_unregister_gates:
	for (i = 0; i < CLK_NUM; i++)
		if (!IS_ERR_OR_NULL(clk_data->hws[i]))
			clk_hw_unregister_gate(clk_data->hws[i]);
	clk_disable_unprepare(tcon_top->bus);
err_disable_ahb:
	clk_disable_unprepare(tcon_top->ahb);
err_assert_reset:
	reset_control_assert(tcon_top->rst);
err_pm_put:
	pm_runtime_put_sync(dev);
err_pm_disable:
	pm_runtime_disable(dev);

	return ret;
}

static void sun8i_tcon_top_unbind(struct device *dev, struct device *master,
				  void *data)
{
	struct sun8i_tcon_top *tcon_top = dev_get_drvdata(dev);
	const struct sun8i_tcon_top_quirks *quirks = device_get_match_data(dev);
	struct clk_hw_onecell_data *clk_data = tcon_top->clk_data;
	int i;

	if (!quirks->lcd_only)
		of_clk_del_provider(dev->of_node);
	for (i = 0; i < CLK_NUM; i++)
		if (clk_data->hws[i])
			clk_hw_unregister_gate(clk_data->hws[i]);

	clk_disable_unprepare(tcon_top->bus);
	clk_disable_unprepare(tcon_top->ahb);
	reset_control_assert(tcon_top->rst);
	pm_runtime_put_sync(dev);
	pm_runtime_disable(dev);
}

static const struct component_ops sun8i_tcon_top_ops = {
	.bind	= sun8i_tcon_top_bind,
	.unbind	= sun8i_tcon_top_unbind,
};

static int sun8i_tcon_top_probe(struct platform_device *pdev)
{
	return component_add(&pdev->dev, &sun8i_tcon_top_ops);
}

static void sun8i_tcon_top_remove(struct platform_device *pdev)
{
	component_del(&pdev->dev, &sun8i_tcon_top_ops);
}

static const struct sun8i_tcon_top_quirks sun8i_r40_tcon_top_quirks = {
	.has_tcon_tv1	= true,
	.has_dsi	= true,
};

static const struct sun8i_tcon_top_quirks sun20i_d1_tcon_top_quirks = {
	.has_dsi	= true,
};

static const struct sun8i_tcon_top_quirks sun50i_h6_tcon_top_quirks = {
	/* Nothing special */
};

static const struct sun8i_tcon_top_quirks sun60i_a733_lcd_top_quirks = {
	.no_de_mux	= true,
	.lcd_only	= true,
};

static const struct sun8i_tcon_top_quirks sun60i_a733_tcon_top_quirks = {
	.no_de_mux	= true,
};

/* sun4i_drv uses this list to check if a device node is a TCON TOP */
const struct of_device_id sun8i_tcon_top_of_table[] = {
	{
		.compatible = "allwinner,sun8i-r40-tcon-top",
		.data = &sun8i_r40_tcon_top_quirks
	},
	{
		.compatible = "allwinner,sun20i-d1-tcon-top",
		.data = &sun20i_d1_tcon_top_quirks
	},
	{
		.compatible = "allwinner,sun50i-h6-tcon-top",
		.data = &sun50i_h6_tcon_top_quirks
	},
	{
		.compatible = "allwinner,sun60i-a733-tcon-lcd-top",
		.data = &sun60i_a733_lcd_top_quirks
	},
	{
		.compatible = "allwinner,sun60i-a733-tcon-top",
		.data = &sun60i_a733_tcon_top_quirks
	},
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, sun8i_tcon_top_of_table);
EXPORT_SYMBOL(sun8i_tcon_top_of_table);

static struct platform_driver sun8i_tcon_top_platform_driver = {
	.probe		= sun8i_tcon_top_probe,
	.remove		= sun8i_tcon_top_remove,
	.driver		= {
		.name		= "sun8i-tcon-top",
		.of_match_table	= sun8i_tcon_top_of_table,
	},
};
module_platform_driver(sun8i_tcon_top_platform_driver);

MODULE_AUTHOR("Jernej Skrabec <jernej.skrabec@siol.net>");
MODULE_DESCRIPTION("Allwinner R40 TCON TOP driver");
MODULE_LICENSE("GPL");
