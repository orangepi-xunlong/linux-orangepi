// SPDX-License-Identifier: GPL-2.0-only
/* A733 PWM v203, continuous output using the SYS_CLK24M source. */
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pwm.h>
#include <linux/reset.h>

#define A733_PWM_PCCR(n)	(0x20 + ((n) / 2) * 4)
#define A733_PWM_PCGR	0x40
#define A733_PWM_PER	0x80
#define A733_PWM_PCR(n)	(0x100 + (n) * 0x40)
#define A733_PWM_PPR(n)	(0x104 + (n) * 0x40)
#define A733_PWM_SOURCE	GENMASK(8, 7)
#define A733_PWM_DIV_M	GENMASK(3, 0)
#define A733_PWM_BUSY	BIT(11)
#define A733_PWM_ACTIVE	BIT(8)
#define A733_PWM_PRESCALE	GENMASK(7, 0)

struct a733_pwm {
	void __iomem *base;
	struct clk *mod;
	struct clk *bus;
};

static int a733_pwm_get_state(struct pwm_chip *chip, struct pwm_device *pwm,
			      struct pwm_state *state)
{
	struct a733_pwm *priv = pwmchip_get_drvdata(chip);
	u32 n = pwm->hwpwm;
	u32 cfg = readl(priv->base + A733_PWM_PCCR(n));
	u32 ctl = readl(priv->base + A733_PWM_PCR(n));
	u32 period = readl(priv->base + A733_PWM_PPR(n));
	u32 gate = readl(priv->base + A733_PWM_PCGR);
	u32 div = FIELD_GET(A733_PWM_DIV_M, cfg);
	u32 src = FIELD_GET(A733_PWM_SOURCE, cfg);
	u64 scale, rate;

	if (div > 8 || src > 1)
		return -EINVAL;
	rate = clk_get_rate(src ? priv->bus : priv->mod);
	if (!rate)
		return -EINVAL;
	scale = (1U << div) * (FIELD_GET(A733_PWM_PRESCALE, ctl) + 1);
	state->enabled = !!(readl(priv->base + A733_PWM_PER) & gate & BIT(n));
	state->polarity = ctl & A733_PWM_ACTIVE ?
		PWM_POLARITY_NORMAL : PWM_POLARITY_INVERSED;
	if (gate & BIT(n + 16))
		return -EOPNOTSUPP;
	state->period = DIV_ROUND_UP_ULL(((period >> 16) + 1) * scale * NSEC_PER_SEC,
				       rate);
	state->duty_cycle = DIV_ROUND_UP_ULL((period & 0xffff) * scale * NSEC_PER_SEC,
					   rate);
	return 0;
}

static int a733_pwm_apply(struct pwm_chip *chip, struct pwm_device *pwm,
			  const struct pwm_state *state)
{
	struct a733_pwm *priv = pwmchip_get_drvdata(chip);
	u32 n = pwm->hwpwm, cfg, gate, enable, ctl, prescale;
	u64 cycles, active, rate;
	int ret;

	enable = readl(priv->base + A733_PWM_PER);
	gate = readl(priv->base + A733_PWM_PCGR);
	if (!state->enabled) {
		writel(enable & ~BIT(n), priv->base + A733_PWM_PER);
		writel(gate & ~BIT(n), priv->base + A733_PWM_PCGR);
		return 0;
	}

	rate = clk_get_rate(priv->mod);
	if (!rate || state->period > div_u64(65535ULL * 256 * NSEC_PER_SEC, rate))
		return -ERANGE;
	cycles = mul_u64_u64_div_u64(rate, state->period, NSEC_PER_SEC);
	if (!cycles)
		return -ERANGE;
	/* Reserve 65536 so 100% duty fits the 16-bit active-cycle field. */
	prescale = DIV_ROUND_UP_ULL(cycles, 65535);
	cycles = div_u64(cycles, prescale);
	active = mul_u64_u64_div_u64(rate, state->duty_cycle,
				    (u64)NSEC_PER_SEC * prescale);
	active = min(active, cycles);
	/* pwm-fan requests period - 1 ns at full speed. For power consumers
	 * avoid a whole clock of inactive time for this sub-clock difference.
	 */
	if (state->usage_power && state->duty_cycle &&
	    state->period - state->duty_cycle == 1)
		active = cycles;

	/* The source and first divider are shared with the adjacent channel. */
	cfg = readl(priv->base + A733_PWM_PCCR(n));
	if ((enable & BIT(n ^ 1)) && (cfg & (A733_PWM_SOURCE | A733_PWM_DIV_M)))
		return -EBUSY;

	writel(enable & ~BIT(n), priv->base + A733_PWM_PER);
	gate = (gate | BIT(n)) & ~BIT(n + 16);
	writel(gate, priv->base + A733_PWM_PCGR);
	cfg &= ~(A733_PWM_SOURCE | A733_PWM_DIV_M);
	writel(cfg, priv->base + A733_PWM_PCCR(n));
	ret = readl_poll_timeout(priv->base + A733_PWM_PCR(n), ctl,
				 !(ctl & A733_PWM_BUSY), 1, 1000);
	if (ret) {
		writel(gate & ~BIT(n), priv->base + A733_PWM_PCGR);
		return ret;
	}
	ctl = prescale - 1;
	if (state->polarity == PWM_POLARITY_NORMAL)
		ctl |= A733_PWM_ACTIVE;
	writel(ctl, priv->base + A733_PWM_PCR(n));
	writel(((cycles - 1) << 16) | active, priv->base + A733_PWM_PPR(n));
	writel(enable | BIT(n), priv->base + A733_PWM_PER);
	return 0;
}

static const struct pwm_ops a733_pwm_ops = {
	.apply = a733_pwm_apply,
	.get_state = a733_pwm_get_state,
};

static void a733_pwm_assert_reset(void *data)
{
	reset_control_assert(data);
}

static int a733_pwm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct reset_control *rst;
	struct a733_pwm *priv;
	struct pwm_chip *chip;
	int ret;

	chip = devm_pwmchip_alloc(dev, 10, sizeof(*priv));
	if (IS_ERR(chip))
		return PTR_ERR(chip);
	priv = pwmchip_get_drvdata(chip);
	priv->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(priv->base))
		return PTR_ERR(priv->base);
	priv->mod = devm_clk_get_enabled(dev, "mod");
	if (IS_ERR(priv->mod))
		return dev_err_probe(dev, PTR_ERR(priv->mod), "module clock\n");
	priv->bus = devm_clk_get_enabled(dev, "bus");
	if (IS_ERR(priv->bus))
		return dev_err_probe(dev, PTR_ERR(priv->bus), "bus clock\n");
	rst = devm_reset_control_get_exclusive(dev, NULL);
	if (IS_ERR(rst))
		return dev_err_probe(dev, PTR_ERR(rst), "reset\n");
	ret = reset_control_deassert(rst);
	if (ret)
		return ret;
	ret = devm_add_action_or_reset(dev, a733_pwm_assert_reset, rst);
	if (ret)
		return ret;
	chip->ops = &a733_pwm_ops;
	return devm_pwmchip_add(dev, chip);
}

static const struct of_device_id a733_pwm_match[] = {
	{ .compatible = "allwinner,sun60i-a733-pwm" },
	{ }
};
MODULE_DEVICE_TABLE(of, a733_pwm_match);

static struct platform_driver a733_pwm_driver = {
	.probe = a733_pwm_probe,
	.driver = {
		.name = "sun60i-a733-pwm",
		.of_match_table = a733_pwm_match,
	},
};
module_platform_driver(a733_pwm_driver);

MODULE_DESCRIPTION("Allwinner A733 continuous PWM output");
MODULE_LICENSE("GPL");
