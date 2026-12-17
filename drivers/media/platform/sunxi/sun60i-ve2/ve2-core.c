// SPDX-License-Identifier: GPL-2.0-only
/*
 * Allwinner A733 E213 video encoder.
 */
#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/reset.h>

#include "sun60i-ve2.h"

static const struct clk_bulk_data e213_clock_ids[] = {
	{ .id = "ahb" }, { .id = "mod" }, { .id = "ram" },
	{ .id = "mbus" }, { .id = "bridge" },
};

static irqreturn_t e213_irq(int irq, void *data)
{
	return ve2_v4l2_irq(data);
}

static int e213_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct ve2_dev *ve;
	int ret;

	ve = devm_kzalloc(dev, sizeof(*ve), GFP_KERNEL);
	if (!ve)
		return -ENOMEM;
	ve->dev = dev;
	platform_set_drvdata(pdev, ve);
	mutex_init(&ve->lock);

	ve->regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(ve->regs))
		return PTR_ERR(ve->regs);
	memcpy(ve->clocks, e213_clock_ids, sizeof(ve->clocks));
	ret = devm_clk_bulk_get(dev, ARRAY_SIZE(ve->clocks), ve->clocks);
	if (ret)
		return ret;
	ve->reset = devm_reset_control_get_exclusive(dev, NULL);
	if (IS_ERR(ve->reset))
		return PTR_ERR(ve->reset);

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	ve->irq = platform_get_irq(pdev, 0);
	if (ve->irq < 0)
		return ve->irq;
	ret = devm_request_irq(dev, ve->irq, e213_irq, IRQF_NO_AUTOEN,
			       dev_name(dev), ve);
	if (ret)
		return ret;

	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;

	return ve2_v4l2_register(ve);
}

static void e213_remove(struct platform_device *pdev)
{
	struct ve2_dev *ve = platform_get_drvdata(pdev);

	ve2_v4l2_unregister(ve);
}

static int e213_runtime_resume(struct device *dev)
{
	struct ve2_dev *ve = dev_get_drvdata(dev);
	int ret;

	ret = clk_bulk_prepare_enable(ARRAY_SIZE(ve->clocks), ve->clocks);
	if (ret)
		return ret;

	ret = reset_control_deassert(ve->reset);
	if (ret)
		clk_bulk_disable_unprepare(ARRAY_SIZE(ve->clocks), ve->clocks);
	else
		enable_irq(ve->irq);

	return ret;
}

static int e213_runtime_suspend(struct device *dev)
{
	struct ve2_dev *ve = dev_get_drvdata(dev);
	int ret;

	disable_irq(ve->irq);
	ret = reset_control_assert(ve->reset);
	if (ret) {
		enable_irq(ve->irq);
		return ret;
	}

	clk_bulk_disable_unprepare(ARRAY_SIZE(ve->clocks), ve->clocks);
	return 0;
}

static DEFINE_RUNTIME_DEV_PM_OPS(e213_pm_ops, e213_runtime_suspend,
				 e213_runtime_resume, NULL);

static const struct of_device_id e213_match[] = {
	{ .compatible = "allwinner,sun60i-a733-video-encoder" },
	{}
};
MODULE_DEVICE_TABLE(of, e213_match);

static struct platform_driver e213_driver = {
	.probe = e213_probe,
	.remove = e213_remove,
	.driver = {
		.name = "sun60i-ve2",
		.pm = pm_ptr(&e213_pm_ops),
		.of_match_table = e213_match,
		.suppress_bind_attrs = true,
	},
};

module_platform_driver(e213_driver);

MODULE_DESCRIPTION("Allwinner A733 E213 video encoder");
MODULE_LICENSE("GPL");
