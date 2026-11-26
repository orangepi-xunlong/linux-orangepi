// SPDX-License-Identifier: GPL-2.0-only
/*
 * Allwinner A733 GPU power sequencing.
 *
 * GPU_TOP is the consumer's PM domain. GPU_CORE must only be requested
 * after the GPU clocks run and the bus reset is released. The reverse
 * sequence powers CORE down before resetting and stopping the GPU.
 */
#include <linux/auxiliary_bus.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/pwrseq/provider.h>
#include <linux/reset.h>
#include <linux/slab.h>

#include <dt-bindings/power/allwinner,sun60i-a733-pck-600.h>

struct sun60i_gpu_pwrseq {
	struct device *dev;
	struct device_node *consumer;
	struct clk_bulk_data clocks[3];
	struct reset_control *reset;
};

static int sun60i_gpu_enable(struct pwrseq_device *pwrseq)
{
	struct sun60i_gpu_pwrseq *ctx = pwrseq_device_get_drvdata(pwrseq);
	int ret;

	ret = clk_bulk_prepare_enable(ARRAY_SIZE(ctx->clocks), ctx->clocks);
	if (ret)
		return ret;

	udelay(1);
	ret = reset_control_deassert(ctx->reset);
	if (ret)
		goto disable_clocks;

	ret = pm_runtime_resume_and_get(ctx->dev);
	if (ret >= 0)
		return 0;

	reset_control_assert(ctx->reset);
disable_clocks:
	clk_bulk_disable_unprepare(ARRAY_SIZE(ctx->clocks), ctx->clocks);
	return ret;
}

static int sun60i_gpu_disable(struct pwrseq_device *pwrseq)
{
	struct sun60i_gpu_pwrseq *ctx = pwrseq_device_get_drvdata(pwrseq);
	int ret;

	ret = pm_runtime_put_sync_suspend(ctx->dev);
	if (ret < 0) {
		/* The sequencing core retains its enable reference on error. */
		pm_runtime_get_noresume(ctx->dev);
		return ret;
	}

	ret = reset_control_assert(ctx->reset);
	clk_bulk_disable_unprepare(ARRAY_SIZE(ctx->clocks), ctx->clocks);
	return ret;
}

static const struct pwrseq_unit_data sun60i_gpu_unit = {
	.name = "gpu-core",
	.enable = sun60i_gpu_enable,
	.disable = sun60i_gpu_disable,
};

static const struct pwrseq_target_data sun60i_gpu_target = {
	.name = "gpu-power",
	.unit = &sun60i_gpu_unit,
};

static const struct pwrseq_target_data *sun60i_gpu_targets[] = {
	&sun60i_gpu_target,
	NULL,
};

static int sun60i_gpu_match(struct pwrseq_device *pwrseq, struct device *dev)
{
	struct sun60i_gpu_pwrseq *ctx = pwrseq_device_get_drvdata(pwrseq);
	struct of_phandle_args spec;
	bool matches;
	int ret;

	if (!of_device_is_compatible(dev->of_node, "allwinner,sun60i-a733-gpu"))
		return PWRSEQ_NO_MATCH;

	ret = of_parse_phandle_with_args(dev->of_node, "power-domains",
					 "#power-domain-cells", 0, &spec);
	if (ret)
		return PWRSEQ_NO_MATCH;
	matches = spec.np == ctx->dev->parent->of_node &&
		  spec.args_count == 1 && spec.args[0] == PD_GPU_TOP;
	of_node_put(spec.np);
	if (!matches)
		return PWRSEQ_NO_MATCH;

	if (ctx->consumer)
		return ctx->consumer == dev->of_node ? PWRSEQ_MATCH_OK : PWRSEQ_NO_MATCH;

	ctx->clocks[0].id = "core";
	ctx->clocks[1].id = "sys";
	ctx->clocks[2].id = "mem";
	ret = clk_bulk_get(dev, ARRAY_SIZE(ctx->clocks), ctx->clocks);
	if (ret)
		return ret;

	ctx->reset = reset_control_get_exclusive(dev, NULL);
	if (IS_ERR(ctx->reset)) {
		ret = PTR_ERR(ctx->reset);
		clk_bulk_put(ARRAY_SIZE(ctx->clocks), ctx->clocks);
		return ret;
	}

	ctx->consumer = of_node_get(dev->of_node);
	return PWRSEQ_MATCH_OK;
}

static void sun60i_gpu_put_resources(void *data)
{
	struct sun60i_gpu_pwrseq *ctx = data;

	if (!ctx->consumer)
		return;
	reset_control_put(ctx->reset);
	clk_bulk_put(ARRAY_SIZE(ctx->clocks), ctx->clocks);
	of_node_put(ctx->consumer);
}

static void sun60i_gpu_detach_domain(void *data)
{
	pm_genpd_remove_device(data);
}

static int sun60i_gpu_probe(struct auxiliary_device *adev,
			    const struct auxiliary_device_id *id)
{
	struct device *dev = &adev->dev;
	struct generic_pm_domain *core = dev_get_platdata(dev);
	struct pwrseq_config config = {};
	struct sun60i_gpu_pwrseq *ctx;
	struct pwrseq_device *pwrseq;
	int ret;

	ctx = devm_kzalloc(dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;
	ctx->dev = dev;

	/* Attach without powering CORE on during driver probe. */
	ret = pm_genpd_add_device(core, dev);
	if (ret)
		return dev_err_probe(dev, ret, "failed to attach GPU_CORE domain\n");
	ret = devm_add_action_or_reset(dev, sun60i_gpu_detach_domain, dev);
	if (ret)
		return ret;
	ret = pm_runtime_set_suspended(dev);
	if (ret)
		return ret;
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;
	ret = devm_add_action_or_reset(dev, sun60i_gpu_put_resources, ctx);
	if (ret)
		return ret;

	/*
	 * The device core resumes the parent when registering a new device.
	 * Parent the sequencer to PCK600 so registration cannot power up
	 * GPU_CORE before sun60i_gpu_enable() enables clocks and releases reset.
	 */
	config.parent = dev->parent;
	config.owner = THIS_MODULE;
	config.drvdata = ctx;
	config.match = sun60i_gpu_match;
	config.targets = sun60i_gpu_targets;
	pwrseq = devm_pwrseq_device_register(dev, &config);
	return PTR_ERR_OR_ZERO(pwrseq);
}

static const struct auxiliary_device_id sun60i_gpu_ids[] = {
	{ .name = "sun55i_pck600.pwrseq-gpu" },
	{},
};
MODULE_DEVICE_TABLE(auxiliary, sun60i_gpu_ids);

static struct auxiliary_driver sun60i_gpu_driver = {
	.driver = {
		.name = "pwrseq-sun60i-gpu",
		.suppress_bind_attrs = true,
	},
	.probe = sun60i_gpu_probe,
	.id_table = sun60i_gpu_ids,
};
module_auxiliary_driver(sun60i_gpu_driver);

MODULE_DESCRIPTION("Allwinner A733 GPU power sequencing driver");
MODULE_LICENSE("GPL");
