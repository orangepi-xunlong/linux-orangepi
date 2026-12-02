// SPDX-License-Identifier: GPL-2.0-only
/* RK3588 PWMv3, channel 3 infrared capture. */

#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <media/rc-core.h>

/* Offsets from channel 3, including the two bank interrupt registers. */
#define PWM_HPR			0x04
#define PWM_LPR			0x08
#define PWM_CTRL		0x0c
#define PWM_INTSTS		0x10
#define PWM_INT_EN		0x14

#define PWM_ENABLE		BIT(0)
#define PWM_CAPTURE		BIT(2)
#define PWM_PRESCALE		GENMASK(14, 12)
#define PWM_DIV_SHIFT		6
#define PWM_CH3_INT		BIT(3)
#define PWM_CH3_HIGH		BIT(11)

struct rk3588_ir {
	void __iomem *base;
	struct rc_dev *rc;
	unsigned long rate;
};

static irqreturn_t rk3588_ir_irq(int irq, void *data)
{
	struct rk3588_ir *ir = data;
	struct ir_raw_event event = {};
	u32 status = readl(ir->base + PWM_INTSTS);
	u32 ticks;

	if (!(status & PWM_CH3_INT))
		return IRQ_NONE;

	/* CH3_Pol identifies the completed interval. The IR input is active low. */
	event.pulse = !(status & PWM_CH3_HIGH);
	ticks = readl(ir->base + (event.pulse ? PWM_LPR : PWM_HPR));
	writel(PWM_CH3_INT, ir->base + PWM_INTSTS);
	event.duration = min_t(u64, div64_ul(((u64)ticks << PWM_DIV_SHIFT) *
					     USEC_PER_SEC, ir->rate), IR_MAX_DURATION);
	if (event.duration)
		ir_raw_event_store_with_timeout(ir->rc, &event);

	return IRQ_HANDLED;
}

static void rk3588_ir_stop(void *data)
{
	struct rk3588_ir *ir = data;
	u32 enable = readl(ir->base + PWM_INT_EN);

	writel(enable & ~PWM_CH3_INT, ir->base + PWM_INT_EN);
	writel(0, ir->base + PWM_CTRL);
	writel(PWM_CH3_INT, ir->base + PWM_INTSTS);
}

static void rk3588_ir_start(struct rk3588_ir *ir)
{
	u32 enable = readl(ir->base + PWM_INT_EN);

	writel(PWM_CH3_INT, ir->base + PWM_INTSTS);
	writel(enable | PWM_CH3_INT, ir->base + PWM_INT_EN);
	writel(FIELD_PREP(PWM_PRESCALE, PWM_DIV_SHIFT) | PWM_CAPTURE | PWM_ENABLE,
	       ir->base + PWM_CTRL);
}

static int rk3588_ir_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct rk3588_ir *ir;
	struct rc_dev *rc;
	struct clk *clk;
	int irq, ret;

	ir = devm_kzalloc(dev, sizeof(*ir), GFP_KERNEL);
	if (!ir)
		return -ENOMEM;
	ir->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(ir->base))
		return PTR_ERR(ir->base);
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	clk = devm_clk_get_enabled(dev, "pclk");
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "cannot enable APB clock\n");
	clk = devm_clk_get_enabled(dev, "pwm");
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "cannot enable capture clock\n");
	ret = devm_clk_rate_exclusive_get(dev, clk);
	if (ret)
		return ret;
	ir->rate = clk_get_rate(clk);
	if (!ir->rate)
		return -EINVAL;

	rk3588_ir_stop(ir);
	rc = devm_rc_allocate_device(dev, RC_DRIVER_IR_RAW);
	if (!rc)
		return -ENOMEM;
	ir->rc = rc;
	rc->device_name = "Rockchip PWM infrared receiver";
	rc->driver_name = KBUILD_MODNAME;
	rc->input_phys = dev_name(dev);
	rc->input_id.bustype = BUS_HOST;
	rc->dev.parent = dev;
	rc->allowed_protocols = RC_PROTO_BIT_ALL_IR_DECODER;
	rc->min_timeout = 1;
	rc->timeout = IR_DEFAULT_TIMEOUT;
	rc->max_timeout = IR_MAX_DURATION;
	rc->rx_resolution = DIV_ROUND_UP(USEC_PER_SEC << PWM_DIV_SHIFT, ir->rate);
	rc->map_name = RC_MAP_EMPTY;
	device_property_read_string(dev, "linux,rc-map-name", &rc->map_name);

	ret = devm_rc_register_device(dev, rc);
	if (ret)
		return ret;
	ret = devm_request_irq(dev, irq, rk3588_ir_irq, IRQF_SHARED, dev_name(dev), ir);
	if (ret)
		return dev_err_probe(dev, ret, "cannot request PWM interrupt\n");
	ret = devm_add_action_or_reset(dev, rk3588_ir_stop, ir);
	if (ret)
		return ret;
	platform_set_drvdata(pdev, ir);
	rk3588_ir_start(ir);
	return 0;
}

static int rk3588_ir_suspend(struct device *dev)
{
	rk3588_ir_stop(dev_get_drvdata(dev));
	return 0;
}

static int rk3588_ir_resume(struct device *dev)
{
	rk3588_ir_start(dev_get_drvdata(dev));
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(rk3588_ir_pm, rk3588_ir_suspend, rk3588_ir_resume);

static const struct of_device_id rk3588_ir_of_match[] = {
	{ .compatible = "rockchip,rk3588-pwm-ir" },
	{}
};
MODULE_DEVICE_TABLE(of, rk3588_ir_of_match);

static struct platform_driver rk3588_ir_driver = {
	.probe = rk3588_ir_probe,
	.driver = {
		.name = "rockchip-pwm-ir-v3",
		.of_match_table = rk3588_ir_of_match,
		.pm = pm_sleep_ptr(&rk3588_ir_pm),
	},
};
module_platform_driver(rk3588_ir_driver);

MODULE_DESCRIPTION("Rockchip RK3588 PWM infrared receiver");
MODULE_LICENSE("GPL");
