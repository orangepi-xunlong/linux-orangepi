// SPDX-License-Identifier: GPL-2.0-or-later

#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/math64.h>
#include <linux/mfd/rockchip-mfpwm.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm.h>
#include <linux/property.h>
#include <media/rc-core.h>

#define IR_CAPTURE_MASK		(PWMV4_INT_LPC | PWMV4_INT_HPC)
#define IR_CAPTURE_SCALE	32
#define IR_CAPTURE_DIV		(2 * IR_CAPTURE_SCALE)

struct rockchip_pwm_ir {
	struct rockchip_mfpwm_func *pwmf;
	struct rc_dev *rc;
	unsigned long rate;
};

static irqreturn_t rockchip_pwm_ir_irq(int irq, void *data)
{
	struct rockchip_pwm_ir *ir = data;
	void __iomem *base = ir->pwmf->base;
	struct ir_raw_event event = {};
	u32 status, ticks;

	status = mfpwm_reg_read(base, PWMV4_REG_INTSTS) & IR_CAPTURE_MASK;
	if (!status)
		return IRQ_NONE;

	if (status == IR_CAPTURE_MASK) {
		mfpwm_reg_write(base, PWMV4_REG_INTSTS, status);
		/* Both edges are pending, so their order is unknown. */
		ir_raw_event_overflow(ir->rc);
		return IRQ_HANDLED;
	}

	/* Each interrupt reports the completed capture for that level. */
	event.pulse = status == PWMV4_INT_LPC;
	ticks = mfpwm_reg_read(base, event.pulse ? PWMV4_REG_LPC : PWMV4_REG_HPC);
	mfpwm_reg_write(base, PWMV4_REG_INTSTS, status);

	event.duration = min_t(u64, div64_ul((u64)ticks * IR_CAPTURE_DIV *
					   USEC_PER_SEC, ir->rate), IR_MAX_DURATION);
	if (event.duration)
		ir_raw_event_store_with_timeout(ir->rc, &event);

	return IRQ_HANDLED;
}

static void rockchip_pwm_ir_disable(struct rockchip_pwm_ir *ir)
{
	void __iomem *base = ir->pwmf->base;

	mfpwm_reg_write(base, PWMV4_REG_INT_EN,
			 PWMV4_INT_LPC_W(false) | PWMV4_INT_HPC_W(false));
	mfpwm_reg_write(base, PWMV4_REG_ENABLE,
			 PWMV4_EN(false) | PWMV4_CLK_EN(false));
	mfpwm_reg_write(base, PWMV4_REG_INTSTS, IR_CAPTURE_MASK);
}

static void rockchip_pwm_ir_enable(struct rockchip_pwm_ir *ir)
{
	void __iomem *base = ir->pwmf->base;

	mfpwm_reg_write(base, PWMV4_REG_CLK_CTRL,
			 PWMV4_CLK_GLOBAL(false) | PWMV4_CLK_PRESCALE_F(0) |
			 PWMV4_CLK_SCALE_F(IR_CAPTURE_SCALE));
	mfpwm_reg_write(base, PWMV4_REG_CTRL, PWMV4_MODE(PWMV4_MODE_CAPTURE));
	mfpwm_reg_write(base, PWMV4_REG_INT_EN,
			 PWMV4_INT_LPC_W(true) | PWMV4_INT_HPC_W(true));
	mfpwm_reg_write(base, PWMV4_REG_ENABLE,
			 PWMV4_EN(true) | PWMV4_CLK_EN(true));
}

static void rockchip_pwm_ir_release(void *data)
{
	struct rockchip_pwm_ir *ir = data;

	disable_irq(ir->pwmf->irq);
	rockchip_pwm_ir_disable(ir);
	clk_disable(ir->pwmf->core);
	clk_rate_exclusive_put(ir->pwmf->core);
	mfpwm_release(ir->pwmf);
}

static int rockchip_pwm_ir_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct rockchip_mfpwm_func *pwmf = dev_get_platdata(dev);
	struct rockchip_pwm_ir *ir;
	struct rc_dev *rc;
	struct clk *pwm_clk;
	int ret;

	ir = devm_kzalloc(dev, sizeof(*ir), GFP_KERNEL);
	if (!ir)
		return -ENOMEM;
	ir->pwmf = pwmf;

	rc = devm_rc_allocate_device(dev, RC_DRIVER_IR_RAW);
	if (!rc)
		return -ENOMEM;
	ir->rc = rc;
	rc->dev.parent = dev;
	rc->device_name = dev_name(dev->parent);
	rc->driver_name = KBUILD_MODNAME;
	rc->input_id.bustype = BUS_HOST;
	rc->allowed_protocols = RC_PROTO_BIT_ALL_IR_DECODER;
	rc->min_timeout = 1;
	rc->timeout = IR_DEFAULT_TIMEOUT;
	rc->max_timeout = IR_MAX_DURATION;
	rc->map_name = RC_MAP_EMPTY;
	device_property_read_string(dev->parent, "linux,rc-map-name", &rc->map_name);

	pwm_clk = devm_get_clk_from_child(dev, dev->parent->of_node, "pwm");
	if (IS_ERR(pwm_clk))
		return dev_err_probe(dev, PTR_ERR(pwm_clk), "Failed to get PWM clock\n");

	ret = mfpwm_acquire(pwmf);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to acquire PWM capture\n");

	ret = clk_set_parent(pwmf->core, pwm_clk);
	if (ret)
		goto err_release;

	ret = clk_rate_exclusive_get(pwmf->core);
	if (ret)
		goto err_release;

	ret = clk_enable(pwmf->core);
	if (ret)
		goto err_put_rate;

	ir->rate = clk_get_rate(pwmf->core);
	if (!ir->rate) {
		ret = -EINVAL;
		goto err_disable_clk;
	}
	rc->rx_resolution = DIV_ROUND_UP(IR_CAPTURE_DIV * USEC_PER_SEC, ir->rate);

	ret = devm_rc_register_device(dev, rc);
	if (ret)
		goto err_disable_clk;

	rockchip_pwm_ir_disable(ir);
	ret = devm_request_irq(dev, pwmf->irq, rockchip_pwm_ir_irq, 0,
			       dev_name(dev), ir);
	if (ret)
		goto err_disable_clk;

	platform_set_drvdata(pdev, ir);
	rockchip_pwm_ir_enable(ir);
	return devm_add_action_or_reset(dev, rockchip_pwm_ir_release, ir);

err_disable_clk:
	clk_disable(pwmf->core);
err_put_rate:
	clk_rate_exclusive_put(pwmf->core);
err_release:
	mfpwm_release(pwmf);
	return dev_err_probe(dev, ret, "Failed to start PWM infrared capture\n");
}

static int rockchip_pwm_ir_suspend(struct device *dev)
{
	struct rockchip_pwm_ir *ir = dev_get_drvdata(dev);

	disable_irq(ir->pwmf->irq);
	rockchip_pwm_ir_disable(ir);

	return 0;
}

static int rockchip_pwm_ir_resume(struct device *dev)
{
	struct rockchip_pwm_ir *ir = dev_get_drvdata(dev);

	rockchip_pwm_ir_enable(ir);
	enable_irq(ir->pwmf->irq);

	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(rockchip_pwm_ir_pm_ops, rockchip_pwm_ir_suspend,
			      rockchip_pwm_ir_resume);

static const struct platform_device_id rockchip_pwm_ir_ids[] = {
	{ .name = "rockchip-pwm-ir" },
	{ }
};
MODULE_DEVICE_TABLE(platform, rockchip_pwm_ir_ids);

static struct platform_driver rockchip_pwm_ir_driver = {
	.probe = rockchip_pwm_ir_probe,
	.id_table = rockchip_pwm_ir_ids,
	.driver = {
		.name = "rockchip-pwm-ir",
		.pm = pm_sleep_ptr(&rockchip_pwm_ir_pm_ops),
	},
};
module_platform_driver(rockchip_pwm_ir_driver);

MODULE_DESCRIPTION("Rockchip PWMv4 infrared receiver");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("ROCKCHIP_MFPWM");
