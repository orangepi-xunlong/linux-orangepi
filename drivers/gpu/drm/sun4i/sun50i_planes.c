// SPDX-License-Identifier: GPL-2.0+
/* Copyright (c) 2026 Jernej Skrabec <jernej.skrabec@gmail.com> */

#include <drm/drm_blend.h>
#include <drm/drm_device.h>

#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>

#include "sun50i_planes.h"
#include "sun60i_de35_rcq.h"
#include "sun60i_de35_tfbd.h"
#include "sun8i_ui_layer.h"
#include "sun8i_vi_layer.h"

static const struct sun50i_planes_quirks sun50i_h616_planes_quirks = {
	.def_map = {
		{
			.map = {0, 6, 7},
			.num_ch = 3,
		},
		{
			.map = {1, 2, 8},
			.num_ch = 3,
		},
	},
	.cfg = {
		.de_type	= SUN8I_MIXER_DE33,
		/*
		 * TODO: All planes support scaling, but driver needs
		 * improvements to properly support it.
		 */
		.scaler_mask    = 0,
		.scanline_yuv	= 4096,
	},
};

static const struct sun50i_planes_quirks sun60i_a733_planes_quirks = {
	.is_de35 = true,
	.def_map = {
		{
			.map = {0, 6, 7, 1, 2, 8},
			.num_ch = 6,
		},
	},
	.cfg = {
		.de_type	= SUN8I_MIXER_DE35,
		.scaler_mask	= GENMASK(8, 6) | GENMASK(2, 0),
		.scanline_yuv	= 4096,
	},
};

/* Physical channels belong to exactly one CRTC, including during modesets. */
static const struct default_map sun60i_dual_map[MAX_DISP] = {
	{ .map = { 0, 6, 1, 8 }, .num_ch = 4 },
	{ .map = { 2, 7 }, .num_ch = 2 },
};

/* Submit only the documented control, size, phase and FIR register banks. */
static const struct sun60i_de35_rcq_block_desc sun60i_a733_plane_blocks[] = {
	/* The channel CSC precedes the overlay, at channel offset 0x800. */
	{ 0x000800, 0x40 }, { 0x001000, 0x100 }, /* vch0 */
	{ 0x020800, 0x40 }, { 0x021000, 0x100 }, /* vch1 */
	{ 0x040800, 0x40 }, { 0x041000, 0x100 }, /* vch2 */
	{ 0x0c1000, 0x90 }, /* uch0 */
	{ 0x0e1000, 0x90 }, /* uch1 */
	{ 0x101000, 0x90 }, /* uch2 */

	/* VCH0 AFBD */
	{ 0x005000, 0x58 },

	/* VCH0 ASU */
	{ 0x004000, 0x14 }, { 0x004020, 0x20 }, { 0x004040, 0x10 },
	{ 0x004050, 0x20 }, { 0x004070, 0x20 },
	{ 0x004100, 0x80 }, { 0x004200, 0x80 }, { 0x004300, 0x80 },
	{ 0x004400, 0x80 }, { 0x004500, 0x80 }, { 0x004600, 0x80 },

	/* VCH1 VSU8 */
	{ 0x024000, 0x14 }, { 0x024040, 0x08 },
	{ 0x024080, 0x1c }, { 0x0240c0, 0x1c },
	{ 0x024200, 0x80 }, { 0x024400, 0x80 }, { 0x024600, 0x80 },

	/* VCH2 VSU8 */
	{ 0x044000, 0x14 }, { 0x044040, 0x08 },
	{ 0x044080, 0x1c }, { 0x0440c0, 0x1c },
	{ 0x044200, 0x80 }, { 0x044400, 0x80 }, { 0x044600, 0x80 },

	/* UCH0 VSU8 */
	{ 0x0c4000, 0x14 }, { 0x0c4040, 0x08 },
	{ 0x0c4080, 0x1c }, { 0x0c40c0, 0x1c },
	{ 0x0c4200, 0x80 }, { 0x0c4400, 0x80 }, { 0x0c4600, 0x80 },

	/* UCH1 VSU8 */
	{ 0x0e4000, 0x14 }, { 0x0e4040, 0x08 },
	{ 0x0e4080, 0x1c }, { 0x0e40c0, 0x1c },
	{ 0x0e4200, 0x80 }, { 0x0e4400, 0x80 }, { 0x0e4600, 0x80 },

	/* UCH2 VSU8 */
	{ 0x104000, 0x14 }, { 0x104040, 0x08 },
	{ 0x104080, 0x1c }, { 0x1040c0, 0x1c },
	{ 0x104200, 0x80 }, { 0x104400, 0x80 }, { 0x104600, 0x80 },

	/* Keep this last so even the initial RCQ omits it when disabled. */
	{ SUN60I_TFBD_BASE, sizeof(struct sun60i_tfbd_regs) },
};

unsigned int sun50i_planes_rcq_num_blocks(void)
{
	return ARRAY_SIZE(sun60i_a733_plane_blocks) - !sun60i_vi_tfbd_enabled();
}

static const struct of_device_id sun50i_planes_of_table[] = {
	{
		.compatible = "allwinner,sun50i-h616-de33-planes",
		.data = &sun50i_h616_planes_quirks
	},
	{
		.compatible = "allwinner,sun60i-a733-de35-planes",
		.data = &sun60i_a733_planes_quirks
	},
	{ }
};
MODULE_DEVICE_TABLE(of, sun50i_planes_of_table);

struct drm_plane **
sun50i_planes_setup(struct device *dev, struct drm_device *drm,
		    unsigned int mixer, bool dual, u32 *channel_mask)
{
	struct sun50i_planes *planes = dev_get_drvdata(dev);
	const struct sun50i_planes_quirks *quirks;
	struct drm_plane **drm_planes;
	const struct default_map *map;
	unsigned int primary, i;

	if (!of_match_node(sun50i_planes_of_table, dev->of_node))
		return ERR_PTR(dev_err_probe(dev, -EINVAL,
					     "Device is not planes driver!\n"));

	if (!planes)
		return ERR_PTR(dev_err_probe(dev, -EINVAL,
					     "Planes driver is not loaded yet!\n"));

	if (mixer >= MAX_DISP)
		return ERR_PTR(dev_err_probe(dev, -EINVAL,
					     "Mixer index is too high!\n"));

	quirks = planes->quirks;
	if (quirks->is_de35 && dual)
		map = &sun60i_dual_map[mixer];
	else
		map = &quirks->def_map[mixer];
	primary = quirks->is_de35 || map->num_ch == 1 ? 0 : 1;

	drm_planes = devm_kcalloc(drm->dev, map->num_ch + 1,
				  sizeof(*drm_planes), GFP_KERNEL);
	if (!drm_planes)
		return ERR_PTR(-ENOMEM);

	for (i = 0; i < map->num_ch; i++) {
		unsigned int phy_ch = map->map[i];
		struct sun8i_layer *layer;
		enum drm_plane_type type;

		/* DE35's VCH0 can scan out both desktop RGB and 4K YUV. */
		if (i == primary)
			type = DRM_PLANE_TYPE_PRIMARY;
		else if (quirks->is_de35 && phy_ch >= UI_PLANE_OFFSET &&
			 i + 1 == map->num_ch)
			/* Each A733 blender ends in its own UI channel (UCH2 or UCH1). */
			type = DRM_PLANE_TYPE_CURSOR;
		else
			type = DRM_PLANE_TYPE_OVERLAY;

		if (phy_ch < UI_PLANE_OFFSET)
			layer = sun8i_vi_layer_init_one(drm, type, planes->regs,
							i, phy_ch, map->num_ch,
							&quirks->cfg);
		else
			layer = sun8i_ui_layer_init_one(drm, type, planes->regs,
							i, phy_ch, map->num_ch,
							&quirks->cfg);

		if (IS_ERR(layer))
			return ERR_PTR(dev_err_probe(drm->dev, PTR_ERR(layer),
						     "Couldn't initialize DRM plane\n"));

		if (quirks->is_de35) {
			int ret;

			ret = drm_plane_create_blend_mode_property(&layer->plane,
								   BIT(DRM_MODE_BLEND_PREMULTI) |
								   BIT(DRM_MODE_BLEND_COVERAGE));
			if (ret)
				return ERR_PTR(ret);
		}

		*channel_mask |= BIT(phy_ch);
		drm_planes[i] = &layer->plane;
	}

	return drm_planes;
}

struct sun60i_de35_rcq *sun50i_planes_get_rcq(struct device *dev)
{
	struct sun50i_planes *planes = dev_get_drvdata(dev);

	return planes ? planes->rcq : NULL;
}

static void sun50i_planes_init_mapping(struct sun50i_planes *planes)
{
	const struct sun50i_planes_quirks *quirks = planes->quirks;
	unsigned int i, j;
	u32 mapping;

	mapping = 0;
	for (j = 0; j < MAX_DISP; j++)
		for (i = 0; i < quirks->def_map[j].num_ch; i++) {
			unsigned int ch = quirks->def_map[j].map[i];

			if (ch < UI_PLANE_OFFSET)
				mapping |= j << (ch * 2);
			else
				mapping |= j << ((ch - UI_PLANE_OFFSET) * 2 + 16);
		}
	regmap_write(planes->mapping, SUNXI_DE33_DE_CHN2CORE_MUX_REG, mapping);

	for (j = 0; j < MAX_DISP; j++) {
		mapping = 0;
		for (i = 0; i < quirks->def_map[j].num_ch; i++) {
			unsigned int ch = quirks->def_map[j].map[i];

			if (ch >= UI_PLANE_OFFSET)
				ch += 2;

			mapping |= ch << (i * 4);
		}
		regmap_write(planes->mapping, SUNXI_DE33_DE_PORT02CHN_MUX_REG + j * 4, mapping);
	}
}

static const struct regmap_config sun50i_planes_regmap_config = {
	.name		= "planes",
	.reg_bits	= 32,
	.val_bits	= 32,
	.reg_stride	= 4,
	.max_register	= 0x17fffc,
};

static int sun50i_planes_probe(struct platform_device *pdev)
{
	struct platform_device *clk_pdev;
	struct device *dev = &pdev->dev;
	struct sun50i_planes *planes;
	struct device_node *np;
	void __iomem *regs;

	planes = devm_kzalloc(dev, sizeof(*planes), GFP_KERNEL);
	if (!planes)
		return -ENOMEM;

	planes->quirks = of_device_get_match_data(dev);
	if (!planes->quirks)
		return dev_err_probe(dev, -EINVAL, "Unable to get quirks\n");

	if (!planes->quirks->is_de35) {
		np = of_parse_phandle(dev->of_node,
				      "allwinner,plane-mapping", 0);
		if (!np)
			return dev_err_probe(dev, -EINVAL, "Missing mapping phandle\n");

		clk_pdev = of_find_device_by_node(np);
		of_node_put(np);
		if (!clk_pdev)
			return dev_err_probe(dev, -EPROBE_DEFER, "Unable to get mapping\n");

		/* Regmap is registered by display clocks driver during its probe. */
		planes->mapping = dev_get_regmap(&clk_pdev->dev, NULL);
		if (!planes->mapping) {
			platform_device_put(clk_pdev);
			return dev_err_probe(dev, -EPROBE_DEFER, "Unable to get regmap\n");
		}

		if (!device_link_add(dev, &clk_pdev->dev,
				     DL_FLAG_AUTOREMOVE_CONSUMER)) {
			platform_device_put(clk_pdev);
			return dev_err_probe(dev, -EINVAL, "Failed to create link\n");
		}
		platform_device_put(clk_pdev);
	}

	regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(regs))
		return PTR_ERR(regs);

	if (planes->quirks->is_de35) {
		int ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(40));

		if (ret)
			return ret;

		planes->regs = sun60i_de35_rcq_regmap_init(dev, regs, 0x100000,
							   sun60i_a733_plane_blocks,
							   sun50i_planes_rcq_num_blocks(),
							   &sun50i_planes_regmap_config,
							   &planes->rcq);
	} else {
		planes->regs = devm_regmap_init_mmio(dev, regs,
						     &sun50i_planes_regmap_config);
	}
	if (IS_ERR(planes->regs))
		return PTR_ERR(planes->regs);

	if (!planes->quirks->is_de35)
		sun50i_planes_init_mapping(planes);

	dev_set_drvdata(dev, planes);

	return 0;
}

struct platform_driver sun50i_planes_platform_driver = {
	.probe		= sun50i_planes_probe,
	.driver		= {
		.name		= "sun50i-planes",
		.of_match_table	= sun50i_planes_of_table,
	},
};
