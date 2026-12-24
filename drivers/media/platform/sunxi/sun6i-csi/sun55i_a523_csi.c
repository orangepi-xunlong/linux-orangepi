// SPDX-License-Identifier: GPL-2.0-only
/*
 * Allwinner A523 CSI capture backend
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/reset.h>

#include <media/videobuf2-dma-contig.h>

#include "sun6i_csi.h"

#include "sun6i_csi_bridge.h"
#define SUN55I_A523_CSI_CCU_MODE			0x000
#define SUN55I_A523_CSI_CCU_MCSI_CLK_MODE		BIT(0)
#define SUN55I_A523_CSI_CCU_MCSI_POST_CLK_MODE	BIT(1)
#define SUN55I_A523_CSI_CCU_CLK_GATING_DISABLE	BIT(31)

#define SUN55I_A523_CSI_CCU_PARSER_CLK_EN		0x004
#define SUN55I_A523_CSI_CCU_MCSI_PARSER0_CLK_EN	BIT(0)
#define SUN55I_A523_CSI_CCU_MCSI_PARSER1_CLK_EN	BIT(1)
#define SUN55I_A523_CSI_CCU_MCSI_COMBO0_CLK_EN	BIT(8)
#define SUN55I_A523_CSI_CCU_MCSI_COMBO1_CLK_EN	BIT(9)
#define SUN55I_A523_CSI_CCU_MCSI_MIPI0_CLK_EN	BIT(16)
#define SUN55I_A523_CSI_CCU_MCSI_MIPI1_CLK_EN	BIT(17)

#define SUN60I_A733_CSI_CCU_PORT_EN(n) (BIT(n) | BIT(8 + (n)) | BIT(16 + (n)))

#define SUN55I_A523_CSI_CCU_ISP_CLK_EN		0x008
#define SUN55I_A523_CSI_CCU_MISP0_CLK_EN	BIT(0)
#define SUN55I_A523_CSI_CCU_MISP0_BRIDGE_CLK_EN	BIT(4)
#define SUN55I_A523_CSI_CCU_MISP0_F2S0_BRIDGE_CH_CLK_EN BIT(12)
#define SUN55I_A523_CSI_CCU_MISP0_S2F0_BRIDGE_CH_CLK_EN BIT(16)
#define SUN55I_A523_CSI_CCU_MISP_BRIDGE_GATING_DISABLE	BIT(20)

#define SUN55I_A523_CSI_CCU_POST0_CLK_EN	0x00c
#define SUN55I_A523_CSI_CCU_POST1_CLK_EN	0x010
#define SUN55I_A523_CSI_CCU_MCSI_BK0_CLK_EN	BIT(0)
#define SUN55I_A523_CSI_CCU_MCSI_VIPP0_CLK_EN	BIT(8)
#define SUN55I_A523_CSI_CCU_MCSI_POST_CLK_EN	BIT(16)

#define SUN55I_A523_CSI_DMA_CH0_INT_EN		0x250
#define SUN55I_A523_CSI_DMA_CH0_INT_STA		0x254

#define SUN55I_A523_CSI_DMA_INT_FRAME_DONE      BIT(1)
#define SUN55I_A523_CSI_DMA_INT_VSYNC_TRIG	BIT(7)
#define SUN55I_A523_CSI_DMA_INT_VIDEO		0x002f00c7
#define SUN55I_A523_CSI_DMA_INT_ALL		0xffffffff

#define SUN60I_A733_CSI_DMA0_BASE		0x05830000
#define SUN60I_A733_CSI_DMA_STRIDE		0x1000
#define SUN60I_A733_CSI_RAW_CHANNELS		2
#define SUN60I_A733_CSI_TOP_OFFSET		0x800

struct sun55i_a523_csi {
	void __iomem		*ccu_base;
	void __iomem		*top_base;
	void __iomem		*parser_base;
	void __iomem		*parsers[SUN6I_CSI_MAX_MIPI_ENDPOINTS];
	u32			parser_clocks;
	unsigned int		parser_id;
	bool			legacy_parser;
	void __iomem		*dma_base;
	struct regmap		*common;
	unsigned int		dma_id;

	struct clk		*clock_bus;
	struct clk		*clock_top;
	struct clk		*clock_mbus;
	struct clk		*clock_isp;
	struct clk		*clock_mbus_isp;
	struct reset_control	*reset;
	bool			is_a733;
};

static irqreturn_t
sun55i_a523_csi_interrupt(int irq, void *private)
{
	struct sun6i_csi_device *csi_dev = private;
	struct sun55i_a523_csi *a523 = csi_dev->priv;
	u32 status;

	status = readl(a523->dma_base + SUN55I_A523_CSI_DMA_CH0_INT_STA);
	if (!status)
		return IRQ_NONE;

	if (status & SUN55I_A523_CSI_DMA_INT_FRAME_DONE)
		sun6i_csi_capture_frame_done(csi_dev);

	if (status & SUN55I_A523_CSI_DMA_INT_VSYNC_TRIG)
		sun6i_csi_capture_sync(csi_dev);

	writel(status, a523->dma_base + SUN55I_A523_CSI_DMA_CH0_INT_STA);
	readl(a523->dma_base + SUN55I_A523_CSI_DMA_CH0_INT_STA);

	return IRQ_HANDLED;
}

static void sun55i_a523_csi_irq_enable(struct sun6i_csi_device *csi_dev)
{
	struct sun55i_a523_csi *a523 = csi_dev->priv;
	u32 value;

	value = readl(a523->dma_base + SUN55I_A523_CSI_DMA_CH0_INT_EN);
	value |= SUN55I_A523_CSI_DMA_INT_VIDEO;
	writel(value, a523->dma_base + SUN55I_A523_CSI_DMA_CH0_INT_EN);
}

static void sun55i_a523_csi_irq_disable(struct sun6i_csi_device *csi_dev)
{
	struct sun55i_a523_csi *a523 = csi_dev->priv;
	u32 value;

	value = readl(a523->dma_base + SUN55I_A523_CSI_DMA_CH0_INT_EN);
	value &= ~SUN55I_A523_CSI_DMA_INT_ALL;
	writel(value, a523->dma_base + SUN55I_A523_CSI_DMA_CH0_INT_EN);
}

static void sun55i_a523_csi_irq_clear(struct sun6i_csi_device *csi_dev)
{
	struct sun55i_a523_csi *a523 = csi_dev->priv;

	writel(SUN55I_A523_CSI_DMA_INT_ALL,
	       a523->dma_base + SUN55I_A523_CSI_DMA_CH0_INT_STA);
	readl(a523->dma_base + SUN55I_A523_CSI_DMA_CH0_INT_STA);
}

static int
sun55i_a523_csi_resources_setup(struct sun6i_csi_device *csi_dev,
				struct platform_device *platform_dev)
{
	struct sun55i_a523_csi *a523;
	struct device *dev = csi_dev->dev;
	struct resource *dma;
	int ret;
	int irq;

	a523 = devm_kzalloc(dev, sizeof(*a523), GFP_KERNEL);
	if (!a523)
		return -ENOMEM;

	a523->is_a733 = of_device_is_compatible(dev_of_node(dev),
					      "allwinner,sun60i-a733-csi");
	if (a523->is_a733 && of_property_present(dev->of_node, "allwinner,csi-common")) {
		a523->common = syscon_regmap_lookup_by_phandle(dev->of_node,
							      "allwinner,csi-common");
		if (IS_ERR(a523->common))
			return PTR_ERR(a523->common);
	} else {
		a523->top_base = devm_platform_ioremap_resource_byname(platform_dev, "top");
		if (IS_ERR(a523->top_base))
			return PTR_ERR(a523->top_base);

		a523->ccu_base = devm_platform_ioremap_resource_byname(platform_dev, "ccu");
		if (IS_ERR(a523->ccu_base))
			return PTR_ERR(a523->ccu_base);
	}

	if (a523->is_a733) {
		unsigned int i;

		for (i = 0; i < ARRAY_SIZE(a523->parsers); i++) {
			char name[12];

			snprintf(name, sizeof(name), "parser%u", i);
			if (!platform_get_resource_byname(platform_dev, IORESOURCE_MEM, name))
				continue;
			a523->parsers[i] =
				devm_platform_ioremap_resource_byname(platform_dev, name);
			if (IS_ERR(a523->parsers[i]))
				return PTR_ERR(a523->parsers[i]);
			a523->parser_clocks |= SUN60I_A733_CSI_CCU_PORT_EN(i);
		}
		if (a523->parser_clocks)
			csi_dev->num_mipi_endpoints = ARRAY_SIZE(a523->parsers);
	}

	/* Older device trees describe the parser as a single resource. */
	if (!a523->parser_clocks) {
		a523->parser_base =
			devm_platform_ioremap_resource_byname(platform_dev, "parser");
		if (IS_ERR(a523->parser_base))
			return PTR_ERR(a523->parser_base);
		if (a523->is_a733) {
			a523->legacy_parser = true;
			a523->parsers[2] = a523->parser_base;
			a523->parser_clocks = SUN60I_A733_CSI_CCU_PORT_EN(2);
		}
	}

	dma = platform_get_resource_byname(platform_dev, IORESOURCE_MEM, "dma");
	if (a523->common) {
		resource_size_t offset;

		if (!dma || dma->start < SUN60I_A733_CSI_DMA0_BASE)
			return -EINVAL;
		offset = dma->start - SUN60I_A733_CSI_DMA0_BASE;
		if (offset % SUN60I_A733_CSI_DMA_STRIDE ||
		    offset / SUN60I_A733_CSI_DMA_STRIDE >= SUN60I_A733_CSI_RAW_CHANNELS)
			return -EINVAL;
		a523->dma_id = offset / SUN60I_A733_CSI_DMA_STRIDE;
	}

	a523->dma_base = devm_ioremap_resource(dev, dma);
	if (IS_ERR(a523->dma_base))
		return PTR_ERR(a523->dma_base);

	a523->clock_bus = devm_clk_get(dev, "bus");
	if (IS_ERR(a523->clock_bus))
		return dev_err_probe(dev, PTR_ERR(a523->clock_bus),
				     "failed to acquire bus clock\n");

	a523->clock_top = devm_clk_get(dev, "top");
	if (IS_ERR(a523->clock_top))
		return dev_err_probe(dev, PTR_ERR(a523->clock_top),
				     "failed to acquire top clock\n");

	a523->clock_mbus = devm_clk_get(dev, "mbus");
	if (IS_ERR(a523->clock_mbus))
		return dev_err_probe(dev, PTR_ERR(a523->clock_mbus),
				     "failed to acquire MBUS clock\n");

	/*
	 * The ISP core clock gates the parser/post and RAW bridge path on A733.
	 * It is optional for variants that do not route capture through ISP1.
	 */
	a523->clock_isp = devm_clk_get_optional(dev, "isp");
	if (IS_ERR(a523->clock_isp))
		return dev_err_probe(dev, PTR_ERR(a523->clock_isp),
				     "failed to acquire ISP clock\n");

	a523->clock_mbus_isp = devm_clk_get_optional(dev, "mbus-isp");
	if (IS_ERR(a523->clock_mbus_isp))
		return dev_err_probe(dev, PTR_ERR(a523->clock_mbus_isp),
				     "failed to acquire ISP MBUS clock\n");

	a523->reset = devm_reset_control_get_shared(dev, NULL);
	if (IS_ERR(a523->reset))
		return dev_err_probe(dev, PTR_ERR(a523->reset),
				     "failed to acquire reset\n");

	csi_dev->priv = a523;

	irq = platform_get_irq(platform_dev, 0);
	if (irq < 0)
		return irq;

	ret = devm_request_irq(dev, irq, sun55i_a523_csi_interrupt, 0,
			       dev_name(dev), csi_dev);
	if (ret)
		return dev_err_probe(dev, ret, "failed to request DMA IRQ\n");

	return 0;
}

static void
sun55i_a523_csi_resources_cleanup(struct sun6i_csi_device *csi_dev)
{
}

static void sun60i_a733_csi_common_enable(struct sun55i_a523_csi *csi)
{
	u32 mask = SUN55I_A523_CSI_CCU_CLK_GATING_DISABLE |
		   SUN55I_A523_CSI_CCU_MCSI_CLK_MODE |
		   SUN55I_A523_CSI_CCU_MCSI_POST_CLK_MODE;
	u32 post = BIT(csi->dma_id) | BIT(8 + csi->dma_id) |
		   SUN55I_A523_CSI_CCU_MCSI_POST_CLK_EN;
	u32 isp = SUN55I_A523_CSI_CCU_MISP0_CLK_EN |
		  SUN55I_A523_CSI_CCU_MISP0_BRIDGE_CLK_EN |
		  SUN55I_A523_CSI_CCU_MISP0_F2S0_BRIDGE_CH_CLK_EN |
		  SUN55I_A523_CSI_CCU_MISP0_S2F0_BRIDGE_CH_CLK_EN;

	regmap_set_bits(csi->common, SUN55I_A523_CSI_CCU_MODE, mask);
	regmap_update_bits(csi->common, SUN55I_A523_CSI_CCU_ISP_CLK_EN,
			   isp | SUN55I_A523_CSI_CCU_MISP_BRIDGE_GATING_DISABLE, isp);
	regmap_set_bits(csi->common, SUN55I_A523_CSI_CCU_POST0_CLK_EN, post);
	regmap_set_bits(csi->common, SUN55I_A523_CSI_CCU_PARSER_CLK_EN, csi->parser_clocks);
}

static int
sun55i_a523_csi_runtime_resume(struct sun6i_csi_device *csi_dev)
{
	struct sun55i_a523_csi *a523 = csi_dev->priv;
	struct device *dev = csi_dev->dev;
	u32 value;
	int ret;

	ret = reset_control_deassert(a523->reset);
	if (ret) {
		dev_err(dev, "failed to deassert CSI reset\n");
		return ret;
	}

	ret = clk_prepare_enable(a523->clock_bus);
	if (ret) {
		dev_err(dev, "failed to enable CSI bus clock\n");
		goto error_reset;
	}

	ret = clk_prepare_enable(a523->clock_mbus);
	if (ret) {
		dev_err(dev, "failed to enable CSI MBUS clock\n");
		goto error_clock_bus;
	}

	ret = clk_prepare_enable(a523->clock_top);
	if (ret) {
		dev_err(dev, "failed to enable CSI top clock\n");
		goto error_clock_mbus;
	}

	ret = clk_prepare_enable(a523->clock_isp);
	if (ret) {
		dev_err(dev, "failed to enable ISP clock\n");
		goto error_clock_top;
	}

	ret = clk_prepare_enable(a523->clock_mbus_isp);
	if (ret) {
		dev_err(dev, "failed to enable ISP MBUS clock\n");
		goto error_clock_isp;
	}

	/*
	 * Match the SUN55IW3 vendor VIN CCU bring-up:
	 * clocks -> 100 us delay -> CCU mode/gates -> combo clocks.
	 */
	usleep_range(100, 120);

	if (a523->common) {
		sun60i_a733_csi_common_enable(a523);
		return 0;
	}

	value = readl(a523->ccu_base + SUN55I_A523_CSI_CCU_MODE);
	value |= SUN55I_A523_CSI_CCU_CLK_GATING_DISABLE |
		 SUN55I_A523_CSI_CCU_MCSI_CLK_MODE |
		 SUN55I_A523_CSI_CCU_MCSI_POST_CLK_MODE;
	writel(value, a523->ccu_base + SUN55I_A523_CSI_CCU_MODE);
	readl(a523->ccu_base + SUN55I_A523_CSI_CCU_MODE);

	value = readl(a523->ccu_base + SUN55I_A523_CSI_CCU_ISP_CLK_EN);
	value |= SUN55I_A523_CSI_CCU_MISP0_CLK_EN |
		 SUN55I_A523_CSI_CCU_MISP0_BRIDGE_CLK_EN |
		 SUN55I_A523_CSI_CCU_MISP0_F2S0_BRIDGE_CH_CLK_EN |
		 SUN55I_A523_CSI_CCU_MISP0_S2F0_BRIDGE_CH_CLK_EN;
	value &= ~SUN55I_A523_CSI_CCU_MISP_BRIDGE_GATING_DISABLE;
	writel(value, a523->ccu_base + SUN55I_A523_CSI_CCU_ISP_CLK_EN);

	value = readl(a523->ccu_base + SUN55I_A523_CSI_CCU_POST0_CLK_EN);
	value |= SUN55I_A523_CSI_CCU_MCSI_BK0_CLK_EN |
		 SUN55I_A523_CSI_CCU_MCSI_VIPP0_CLK_EN |
		 SUN55I_A523_CSI_CCU_MCSI_POST_CLK_EN;
	writel(value, a523->ccu_base + SUN55I_A523_CSI_CCU_POST0_CLK_EN);

	value = readl(a523->ccu_base + SUN55I_A523_CSI_CCU_POST1_CLK_EN);
	value |= SUN55I_A523_CSI_CCU_MCSI_BK0_CLK_EN |
		 SUN55I_A523_CSI_CCU_MCSI_VIPP0_CLK_EN |
		 SUN55I_A523_CSI_CCU_MCSI_POST_CLK_EN;
	writel(value, a523->ccu_base + SUN55I_A523_CSI_CCU_POST1_CLK_EN);

	/*
	 * Enable clocks for parsers, combo modules, and MIPI receivers.
	 */
	value = readl(a523->ccu_base + SUN55I_A523_CSI_CCU_PARSER_CLK_EN);
	if (a523->is_a733)
		value |= a523->parser_clocks;
	else
		value |= SUN55I_A523_CSI_CCU_MCSI_PARSER0_CLK_EN |
			 SUN55I_A523_CSI_CCU_MCSI_PARSER1_CLK_EN |
			 SUN55I_A523_CSI_CCU_MCSI_COMBO0_CLK_EN |
			 SUN55I_A523_CSI_CCU_MCSI_COMBO1_CLK_EN |
			 SUN55I_A523_CSI_CCU_MCSI_MIPI0_CLK_EN |
			 SUN55I_A523_CSI_CCU_MCSI_MIPI1_CLK_EN;
	writel(value, a523->ccu_base + SUN55I_A523_CSI_CCU_PARSER_CLK_EN);
	readl(a523->ccu_base + SUN55I_A523_CSI_CCU_PARSER_CLK_EN);

	return 0;

error_clock_isp:
	clk_disable_unprepare(a523->clock_isp);

error_clock_top:
	clk_disable_unprepare(a523->clock_top);

error_clock_mbus:
	clk_disable_unprepare(a523->clock_mbus);

error_clock_bus:
	clk_disable_unprepare(a523->clock_bus);

error_reset:
	reset_control_assert(a523->reset);

	return ret;
}

static void
sun55i_a523_csi_runtime_suspend(struct sun6i_csi_device *csi_dev)
{
	struct sun55i_a523_csi *a523 = csi_dev->priv;
	u32 value;

	if (a523->common) {
		regmap_clear_bits(a523->common, SUN55I_A523_CSI_CCU_PARSER_CLK_EN,
				  a523->parser_clocks);
		regmap_clear_bits(a523->common, SUN55I_A523_CSI_CCU_POST0_CLK_EN,
				  BIT(a523->dma_id) | BIT(8 + a523->dma_id));
		goto clocks;
	}

	value = readl(a523->ccu_base + SUN55I_A523_CSI_CCU_PARSER_CLK_EN);
	if (a523->is_a733)
		value &= ~a523->parser_clocks;
	else
		value &= ~(SUN55I_A523_CSI_CCU_MCSI_PARSER0_CLK_EN |
			   SUN55I_A523_CSI_CCU_MCSI_PARSER1_CLK_EN |
			   SUN55I_A523_CSI_CCU_MCSI_COMBO0_CLK_EN |
			   SUN55I_A523_CSI_CCU_MCSI_COMBO1_CLK_EN |
			   SUN55I_A523_CSI_CCU_MCSI_MIPI0_CLK_EN |
			   SUN55I_A523_CSI_CCU_MCSI_MIPI1_CLK_EN);
	writel(value, a523->ccu_base + SUN55I_A523_CSI_CCU_PARSER_CLK_EN);

	value = readl(a523->ccu_base + SUN55I_A523_CSI_CCU_POST1_CLK_EN);
	value &= ~(SUN55I_A523_CSI_CCU_MCSI_BK0_CLK_EN |
		   SUN55I_A523_CSI_CCU_MCSI_VIPP0_CLK_EN |
		   SUN55I_A523_CSI_CCU_MCSI_POST_CLK_EN);
	writel(value, a523->ccu_base + SUN55I_A523_CSI_CCU_POST1_CLK_EN);

	value = readl(a523->ccu_base + SUN55I_A523_CSI_CCU_POST0_CLK_EN);
	value &= ~(SUN55I_A523_CSI_CCU_MCSI_BK0_CLK_EN |
		   SUN55I_A523_CSI_CCU_MCSI_VIPP0_CLK_EN |
		   SUN55I_A523_CSI_CCU_MCSI_POST_CLK_EN);
	writel(value, a523->ccu_base + SUN55I_A523_CSI_CCU_POST0_CLK_EN);

	value = readl(a523->ccu_base + SUN55I_A523_CSI_CCU_ISP_CLK_EN);
	value &= ~(SUN55I_A523_CSI_CCU_MISP0_CLK_EN |
		   SUN55I_A523_CSI_CCU_MISP0_BRIDGE_CLK_EN |
		   SUN55I_A523_CSI_CCU_MISP0_F2S0_BRIDGE_CH_CLK_EN |
		   SUN55I_A523_CSI_CCU_MISP0_S2F0_BRIDGE_CH_CLK_EN);
	writel(value, a523->ccu_base + SUN55I_A523_CSI_CCU_ISP_CLK_EN);

	value = readl(a523->ccu_base + SUN55I_A523_CSI_CCU_MODE);
	value &= ~(SUN55I_A523_CSI_CCU_MCSI_CLK_MODE |
		   SUN55I_A523_CSI_CCU_MCSI_POST_CLK_MODE);
	value |= SUN55I_A523_CSI_CCU_CLK_GATING_DISABLE;
	writel(value, a523->ccu_base + SUN55I_A523_CSI_CCU_MODE);
	readl(a523->ccu_base + SUN55I_A523_CSI_CCU_MODE);

clocks:
	clk_disable_unprepare(a523->clock_mbus_isp);
	clk_disable_unprepare(a523->clock_isp);
	clk_disable_unprepare(a523->clock_top);
	clk_disable_unprepare(a523->clock_mbus);
	clk_disable_unprepare(a523->clock_bus);
	reset_control_assert(a523->reset);
}

#define SUN55I_A523_CSI_DMA_CH0_CFG		0x204
#define SUN55I_A523_CSI_DMA_CH0_HSIZE		0x210
#define SUN55I_A523_CSI_DMA_CH0_VSIZE		0x214
#define SUN55I_A523_CSI_DMA_CH0_BUF_LEN	0x238
#define SUN55I_A523_CSI_DMA_CH0_F0_BUFA		0x220
#define SUN55I_A523_CSI_DMA_CH0_FLIP_SIZE	0x23c

#define SUN55I_A523_CSI_DMA_CFG_FIELD_EITHER	(2 << 10)
#define SUN55I_A523_CSI_DMA_CFG_RAW10		(1 << 16)

static void
sun55i_a523_csi_capture_configure(struct sun6i_csi_device *csi_dev)
{
	struct sun55i_a523_csi *a523 = csi_dev->priv;
	unsigned int width, height;
	u32 pixelformat;
	u32 stride;
	u32 value;

	sun6i_csi_capture_dimensions(csi_dev, &width, &height);
	sun6i_csi_capture_format(csi_dev, &pixelformat, NULL);

	switch (pixelformat) {
	case V4L2_PIX_FMT_SBGGR10:
	case V4L2_PIX_FMT_SGBRG10:
	case V4L2_PIX_FMT_SGRBG10:
	case V4L2_PIX_FMT_SRGGB10:
		break;
	default:
		dev_warn(csi_dev->dev,
			 "unsupported A523 capture format: %p4cc\n",
			 &pixelformat);
		return;
	}

	stride = width * 2;

	value = SUN55I_A523_CSI_DMA_CFG_FIELD_EITHER |
		SUN55I_A523_CSI_DMA_CFG_RAW10;
	writel(value, a523->dma_base + SUN55I_A523_CSI_DMA_CH0_CFG);

	writel(width << 16,
	       a523->dma_base + SUN55I_A523_CSI_DMA_CH0_HSIZE);
	writel(height << 16,
	       a523->dma_base + SUN55I_A523_CSI_DMA_CH0_VSIZE);

	writel((stride << 16) | stride,
	       a523->dma_base + SUN55I_A523_CSI_DMA_CH0_BUF_LEN);
	writel((height << 16) | width,
	       a523->dma_base + SUN55I_A523_CSI_DMA_CH0_FLIP_SIZE);
}

static void
sun55i_a523_csi_buffer_configure(struct sun6i_csi_device *csi_dev,
				 struct sun6i_csi_buffer *csi_buffer)
{
	struct sun55i_a523_csi *a523 = csi_dev->priv;
	struct vb2_buffer *vb2_buffer = &csi_buffer->v4l2_buffer.vb2_buf;
	dma_addr_t address;

	address = vb2_dma_contig_plane_dma_addr(vb2_buffer, 0);

	writel(address >> 2,
	       a523->dma_base + SUN55I_A523_CSI_DMA_CH0_F0_BUFA);
}

#define SUN55I_A523_CSI_TOP_EN_REG		0x000
#define SUN55I_A523_CSI_TOP_EN			BIT(0)
#define SUN55I_A523_CSI_TOP_ISP_BRIDGE_EN	BIT(3)
#define SUN55I_A523_CSI_TOP_ISP_F2S0_BRIDGE_EN	BIT(12)
#define SUN55I_A523_CSI_TOP_ISP_S0F2_BRIDGE_EN	BIT(16)
#define SUN55I_A523_CSI_TOP_ISP0_IN0		0x030
#define SUN60I_A733_CSI_TOP_ISP1_IN0		0x040
#define SUN60I_A733_CSI_TOP_DMA0_IN		0x0a0
#define SUN60I_A733_CSI_TOP_DMA_IN_ISP1_CH0	4
#define SUN55I_A523_CSI_TOP_VIPP0_IN		0x0a0
#define SUN55I_A523_CSI_TOP_MBUS_REQ_MAX	0x0f0

#define SUN55I_A523_CSI_PRS_EN			0x000
#define SUN55I_A523_CSI_PRS_MCSI_IF_CFG	0x008
#define SUN55I_A523_CSI_PRS_CH0_INFMT		0x024
#define SUN55I_A523_CSI_PRS_CH0_HSIZE		0x028
#define SUN55I_A523_CSI_PRS_CH0_VSIZE		0x02c

#define SUN55I_A523_CSI_TOP_PARSER0_CH0	0
#define SUN55I_A523_CSI_TOP_PARSER1_CH0	4

#define SUN55I_A523_CSI_DMA_TOP_EN		0x000
#define SUN55I_A523_CSI_DMA_CH0_EN		0x200
#define SUN55I_A523_CSI_DMA_EN			BIT(0)

#define SUN55I_A523_CSI_PRS_CAP			0x00c
#define SUN55I_A523_CSI_PRS_EN_MCSI		0x80008003
#define SUN55I_A523_CSI_PRS_CAP_CH0_VCAP	BIT(1)

static void
sun55i_a523_csi_bridge_configure(struct sun6i_csi_device *csi_dev,
				 struct sun6i_csi_bridge_source *source)
{
	struct sun55i_a523_csi *a523 = csi_dev->priv;
	unsigned int width, height;
	u32 mbus_code;

	if (source->endpoint.base.port != SUN6I_CSI_PORT_MIPI_CSI2) {
		dev_warn(csi_dev->dev, "A523 CSI only supports MIPI CSI-2 input\n");
		return;
	}

	sun6i_csi_bridge_dimensions(csi_dev, &width, &height);
	sun6i_csi_bridge_format(csi_dev, &mbus_code, NULL);
	switch (mbus_code) {
	case MEDIA_BUS_FMT_SBGGR10_1X10:
	case MEDIA_BUS_FMT_SGBRG10_1X10:
	case MEDIA_BUS_FMT_SGRBG10_1X10:
	case MEDIA_BUS_FMT_SRGGB10_1X10:
		break;
	default:
		dev_warn(csi_dev->dev,
			 "unsupported A523 media bus format: 0x%04x\n",
			 mbus_code);
		return;
	}

	if (a523->common) {
		/* ISP1 and ISP2 are independent RAW pass-through routes. */
		unsigned int isp = a523->dma_id + 1;

		regmap_write(a523->common, SUN60I_A733_CSI_TOP_OFFSET +
			     SUN55I_A523_CSI_TOP_ISP0_IN0 + isp * 0x10,
			     a523->parser_id * 4);
		regmap_write(a523->common, SUN60I_A733_CSI_TOP_OFFSET +
			     SUN60I_A733_CSI_TOP_DMA0_IN + a523->dma_id * 4,
			     isp * 4);
	} else if (a523->is_a733) {
		/* A733 ISP1 is a pass-through channel for raw capture. */
		writel(a523->parser_id * 4,
		       a523->top_base + SUN60I_A733_CSI_TOP_ISP1_IN0);
		writel(SUN60I_A733_CSI_TOP_DMA_IN_ISP1_CH0,
		       a523->top_base + SUN60I_A733_CSI_TOP_DMA0_IN);
	} else {
		writel(SUN55I_A523_CSI_TOP_PARSER1_CH0,
		       a523->top_base + SUN55I_A523_CSI_TOP_ISP0_IN0);
		writel(0, a523->top_base + SUN55I_A523_CSI_TOP_VIPP0_IN);
	}

	/* Progressive RAW input on MCSI channel 0. */
	writel(0, a523->parser_base + SUN55I_A523_CSI_PRS_MCSI_IF_CFG);
	writel(0, a523->parser_base + SUN55I_A523_CSI_PRS_CH0_INFMT);
	writel(width << 16,
	       a523->parser_base + SUN55I_A523_CSI_PRS_CH0_HSIZE);
	writel(height << 16,
	       a523->parser_base + SUN55I_A523_CSI_PRS_CH0_VSIZE);
}

static int sun55i_a523_csi_stream_prepare(struct sun6i_csi_device *csi_dev,
					  struct sun6i_csi_bridge_source *source)
{
	struct sun55i_a523_csi *a523 = csi_dev->priv;

	if (source->endpoint.base.port != SUN6I_CSI_PORT_MIPI_CSI2)
		return -EINVAL;

	if (a523->is_a733) {
		a523->parser_id = a523->legacy_parser ? 2 : source->endpoint.base.id;
		if (a523->parser_id >= ARRAY_SIZE(a523->parsers) ||
		    !a523->parsers[a523->parser_id])
			return -EINVAL;
		a523->parser_base = a523->parsers[a523->parser_id];
	}

	return 0;
}

static void sun55i_a523_csi_bridge_enable(struct sun6i_csi_device *csi_dev)
{
	struct sun55i_a523_csi *a523 = csi_dev->priv;
	u32 top = SUN55I_A523_CSI_TOP_EN | SUN55I_A523_CSI_TOP_ISP_BRIDGE_EN |
		  SUN55I_A523_CSI_TOP_ISP_F2S0_BRIDGE_EN |
		  SUN55I_A523_CSI_TOP_ISP_S0F2_BRIDGE_EN;
	u32 value;

	/* Enable CSI TOP module, ISP bridge, bridge channels 0, and max MBUS requests */
	if (a523->common) {
		regmap_set_bits(a523->common, SUN60I_A733_CSI_TOP_OFFSET +
				SUN55I_A523_CSI_TOP_EN_REG, top);
		regmap_write(a523->common, SUN60I_A733_CSI_TOP_OFFSET +
			     SUN55I_A523_CSI_TOP_MBUS_REQ_MAX, 0x000f0f0f);
	} else {
		writel(top, a523->top_base + SUN55I_A523_CSI_TOP_EN_REG);
		writel(0x000f0f0f, a523->top_base + SUN55I_A523_CSI_TOP_MBUS_REQ_MAX);
	}

	value = readl(a523->dma_base + SUN55I_A523_CSI_DMA_TOP_EN);
	value |= SUN55I_A523_CSI_DMA_EN;
	writel(value, a523->dma_base + SUN55I_A523_CSI_DMA_TOP_EN);

	value = readl(a523->dma_base + SUN55I_A523_CSI_DMA_CH0_EN);
	value |= SUN55I_A523_CSI_DMA_EN;
	writel(value, a523->dma_base + SUN55I_A523_CSI_DMA_CH0_EN);

	/* Tina/vendor parser reset toggle sequence */
	writel(BIT(15) | BIT(0), a523->parser_base + SUN55I_A523_CSI_PRS_EN);
	writel(BIT(15), a523->parser_base + SUN55I_A523_CSI_PRS_EN);
	writel(BIT(15) | BIT(0), a523->parser_base + SUN55I_A523_CSI_PRS_EN);
	writel(SUN55I_A523_CSI_PRS_EN_MCSI,
	       a523->parser_base + SUN55I_A523_CSI_PRS_EN);
	writel(SUN55I_A523_CSI_PRS_CAP_CH0_VCAP,
	       a523->parser_base + SUN55I_A523_CSI_PRS_CAP);
}

static void sun55i_a523_csi_bridge_disable(struct sun6i_csi_device *csi_dev)
{
	struct sun55i_a523_csi *a523 = csi_dev->priv;
	u32 value;

	value = readl(a523->dma_base + SUN55I_A523_CSI_DMA_CH0_EN);
	value &= ~SUN55I_A523_CSI_DMA_EN;
	writel(value, a523->dma_base + SUN55I_A523_CSI_DMA_CH0_EN);

	value = readl(a523->dma_base + SUN55I_A523_CSI_DMA_TOP_EN);
	value &= ~SUN55I_A523_CSI_DMA_EN;
	writel(value, a523->dma_base + SUN55I_A523_CSI_DMA_TOP_EN);

	writel(0, a523->parser_base + SUN55I_A523_CSI_PRS_CAP);
	writel(0, a523->parser_base + SUN55I_A523_CSI_PRS_EN);

	if (!a523->common)
		writel(0, a523->top_base + SUN55I_A523_CSI_TOP_EN_REG);
}

static const struct sun6i_csi_hw_ops sun55i_a523_csi_hw_ops = {
	.resources_setup	= sun55i_a523_csi_resources_setup,
	.resources_cleanup	= sun55i_a523_csi_resources_cleanup,
	.runtime_resume		= sun55i_a523_csi_runtime_resume,
	.runtime_suspend	= sun55i_a523_csi_runtime_suspend,
	.irq_enable		= sun55i_a523_csi_irq_enable,
	.irq_disable		= sun55i_a523_csi_irq_disable,
	.irq_clear		= sun55i_a523_csi_irq_clear,
	.bridge_enable		= sun55i_a523_csi_bridge_enable,
	.bridge_disable		= sun55i_a523_csi_bridge_disable,
	.stream_prepare		= sun55i_a523_csi_stream_prepare,
	.bridge_configure	= sun55i_a523_csi_bridge_configure,
	.capture_configure	= sun55i_a523_csi_capture_configure,
	.buffer_configure	= sun55i_a523_csi_buffer_configure,
};

const struct sun6i_csi_variant sun55i_a523_csi_variant = {
	.hw_ops			= &sun55i_a523_csi_hw_ops,
	.source_stream_last	= true,
};
