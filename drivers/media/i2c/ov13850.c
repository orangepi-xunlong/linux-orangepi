// SPDX-License-Identifier: GPL-2.0-only
/*
 * OmniVision OV13850, four-lane CSI-2 with a 24 MHz reference clock.
 * Register fields from OV13850 rev 2A, sections 2.9, 3 and 6.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <media/v4l2-cci.h>
#include <media/v4l2-common.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>

#define OV13850_STREAM		CCI_REG8(0x0100)
#define OV13850_RESET		CCI_REG8(0x0103)
#define OV13850_ID		CCI_REG16(0x300a)
#define OV13850_CHIP_ID		0xd850
#define OV13850_EXPOSURE	CCI_REG24(0x3500)
#define OV13850_GAIN		CCI_REG16(0x350a)
#define OV13850_PATTERN		CCI_REG8(0x5e00)
#define OV13850_CODE		MEDIA_BUS_FMT_SBGGR10_1X10
/* OV13850 datasheet, sections 3.1 and 4.2. */
#define OV13850_NATIVE_WIDTH	4256
#define OV13850_NATIVE_HEIGHT	3152
#define OV13850_ACTIVE_LEFT	16
#define OV13850_ACTIVE_TOP	8
#define OV13850_ACTIVE_WIDTH	4224
#define OV13850_ACTIVE_HEIGHT	3136
#define OV13850_XCLK		24000000
#define OV13850_LANES		4

struct ov13850_mode {
	u32 width;
	u32 height;
	u32 line_length;
	u32 frame_length;
	u32 timing_rate;
};

static const s64 ov13850_freqs[] = { 576000000, 300000000 };

static const struct ov13850_mode ov13850_modes[] = {
	{
		.width = OV13850_ACTIVE_WIDTH,
		.height = OV13850_ACTIVE_HEIGHT,
		.line_length = 4800,
		.frame_length = 3328,
		.timing_rate = 307200000,
	},
	{
		.width = OV13850_ACTIVE_WIDTH / 2,
		.height = OV13850_ACTIVE_HEIGHT / 2,
		.line_length = 2400,
		.frame_length = 3328,
		.timing_rate = 240000000,
	},
};

static const char * const ov13850_patterns[] = { "Disabled", "Color Bars" };

struct ov13850 {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *exposure;
	const struct ov13850_mode *mode;
	unsigned long modes;
	struct clk *xclk;
	struct gpio_desc *reset;
	struct gpio_desc *pwdn;
	struct regulator_bulk_data rails[3];
	unsigned int num_rails;
	struct regmap *map;
	struct device *dev;
};

static inline struct ov13850 *to_ov13850(struct v4l2_subdev *sd)
{
	return container_of(sd, struct ov13850, sd);
}

static u64 ov13850_pixel_rate(const struct ov13850_mode *mode)
{
	return ov13850_freqs[mode - ov13850_modes] * 2ULL * OV13850_LANES / 10;
}

static struct v4l2_fract ov13850_interval(const struct ov13850_mode *mode)
{
	return (struct v4l2_fract) {
		.numerator = mode->line_length * mode->frame_length,
		.denominator = mode->timing_rate,
	};
}

static bool ov13850_mode_available(const void *modes, size_t index,
				   const void *context)
{
	const struct ov13850 *ov = context;

	return test_bit(index, &ov->modes);
}

static int ov13850_power_on(struct device *dev)
{
	struct ov13850 *ov = to_ov13850(dev_get_drvdata(dev));
	int ret;

	ret = regulator_bulk_enable(ov->num_rails, ov->rails);
	if (ret)
		return ret;

	ret = clk_prepare_enable(ov->xclk);
	if (ret) {
		regulator_bulk_disable(ov->num_rails, ov->rails);
		return ret;
	}

	usleep_range(5000, 6000);
	gpiod_set_value_cansleep(ov->pwdn, 0);
	usleep_range(1000, 2000);
	gpiod_set_value_cansleep(ov->reset, 0);
	usleep_range(10000, 12000);
	return 0;
}

static int ov13850_power_off(struct device *dev)
{
	struct ov13850 *ov = to_ov13850(dev_get_drvdata(dev));

	gpiod_set_value_cansleep(ov->reset, 1);
	gpiod_set_value_cansleep(ov->pwdn, 1);
	clk_disable_unprepare(ov->xclk);
	return regulator_bulk_disable(ov->num_rails, ov->rails);
}

static int ov13850_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct ov13850 *ov = container_of(ctrl->handler, struct ov13850, ctrls);
	int ret = 0;

	if (pm_runtime_get_if_in_use(ov->dev) <= 0)
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_EXPOSURE:
		ret = cci_write(ov->map, OV13850_EXPOSURE, ctrl->val << 4, NULL);
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		ret = cci_write(ov->map, OV13850_GAIN, ctrl->val, NULL);
		break;
	case V4L2_CID_TEST_PATTERN:
		ret = cci_write(ov->map, OV13850_PATTERN,
				ctrl->val ? BIT(7) : 0, NULL);
		break;
	default:
		ret = -EINVAL;
	}
	pm_runtime_put(ov->dev);
	return ret;
}

static const struct v4l2_ctrl_ops ov13850_ctrl_ops = {
	.s_ctrl = ov13850_set_ctrl,
};

static int ov13850_init_controls(struct ov13850 *ov)
{
	struct v4l2_fwnode_device_properties props;
	struct v4l2_ctrl_handler *h = &ov->ctrls;
	const struct v4l2_ctrl_ops *ops = &ov13850_ctrl_ops;
	const struct ov13850_mode *mode = ov->mode;
	u32 hblank = mode->line_length - mode->width;
	u32 vblank = mode->frame_length - mode->height;

	v4l2_ctrl_handler_init(h, 8);
	ov->link_freq = v4l2_ctrl_new_int_menu(h, NULL, V4L2_CID_LINK_FREQ,
					     ARRAY_SIZE(ov13850_freqs) - 1,
					     mode - ov13850_modes, ov13850_freqs);
	ov->pixel_rate = v4l2_ctrl_new_std(h, NULL, V4L2_CID_PIXEL_RATE,
					  0, ov13850_pixel_rate(&ov13850_modes[0]),
					  1, ov13850_pixel_rate(mode));
	ov->hblank = v4l2_ctrl_new_std(h, NULL, V4L2_CID_HBLANK,
				       hblank, hblank, 1, hblank);
	ov->vblank = v4l2_ctrl_new_std(h, NULL, V4L2_CID_VBLANK,
				       vblank, vblank, 1, vblank);
	ov->exposure = v4l2_ctrl_new_std(h, ops, V4L2_CID_EXPOSURE,
					 1, mode->frame_length - 8, 1, 800);
	if (h->error)
		return h->error;
	ov->link_freq->menu_skip_mask = ~ov->modes;
	ov->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	ov->pixel_rate->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	ov->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	ov->vblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	v4l2_ctrl_new_std(h, ops, V4L2_CID_ANALOGUE_GAIN, 16, 248, 1, 16);
	v4l2_ctrl_new_std_menu_items(h, ops, V4L2_CID_TEST_PATTERN,
				     ARRAY_SIZE(ov13850_patterns) - 1, 0, 0,
				     ov13850_patterns);
	ov->sd.ctrl_handler = h;
	ov->sd.state_lock = h->lock;
	if (v4l2_fwnode_device_parse(ov->dev, &props))
		return -EINVAL;
	v4l2_ctrl_new_fwnode_properties(h, ops, &props);
	return h->error;
}

/*
 * RAW10 initialization from the OV13850 settings used by Allwinner VIN.
 * Leave stream control, exposure and gain to the V4L2 driver.
 */
static const struct cci_reg_sequence ov13850_common_regs[] = {
	{ CCI_REG8(0x0102), 0x01 },
	{ CCI_REG8(0x0300), 0x01 },
	{ CCI_REG8(0x0301), 0x00 },
	{ CCI_REG8(0x0302), 0x28 },
	{ CCI_REG8(0x0303), 0x00 },
	{ CCI_REG8(0x030a), 0x00 },
	{ CCI_REG8(0x300f), 0x11 },
	{ CCI_REG8(0x3010), 0x01 },
	{ CCI_REG8(0x3011), 0x76 },
	{ CCI_REG8(0x3012), 0x41 },
	{ CCI_REG8(0x3013), 0x12 },
	{ CCI_REG8(0x3014), 0x11 },
	{ CCI_REG8(0x301f), 0x03 },
	{ CCI_REG8(0x3106), 0x00 },
	{ CCI_REG8(0x3210), 0x47 },
	{ CCI_REG8(0x3500), 0x00 },
	{ CCI_REG8(0x3501), 0x80 },
	{ CCI_REG8(0x3502), 0xff },
	{ CCI_REG8(0x3506), 0x00 },
	{ CCI_REG8(0x3507), 0x02 },
	{ CCI_REG8(0x3508), 0x00 },
	{ CCI_REG8(0x350a), 0x01 },
	{ CCI_REG8(0x350b), 0x80 },
	{ CCI_REG8(0x350e), 0x00 },
	{ CCI_REG8(0x350f), 0x10 },
	{ CCI_REG8(0x351a), 0x00 },
	{ CCI_REG8(0x351b), 0x10 },
	{ CCI_REG8(0x351c), 0x00 },
	{ CCI_REG8(0x351d), 0x20 },
	{ CCI_REG8(0x351e), 0x00 },
	{ CCI_REG8(0x351f), 0x40 },
	{ CCI_REG8(0x3520), 0x00 },
	{ CCI_REG8(0x3521), 0x80 },
	{ CCI_REG8(0x3600), 0xc0 },
	{ CCI_REG8(0x3601), 0xfc },
	{ CCI_REG8(0x3602), 0x02 },
	{ CCI_REG8(0x3603), 0x78 },
	{ CCI_REG8(0x3604), 0xb1 },
	{ CCI_REG8(0x3605), 0xb5 },
	{ CCI_REG8(0x3606), 0x73 },
	{ CCI_REG8(0x3607), 0x07 },
	{ CCI_REG8(0x3609), 0x40 },
	{ CCI_REG8(0x360a), 0x30 },
	{ CCI_REG8(0x360b), 0x91 },
	{ CCI_REG8(0x360c), 0x49 },
	{ CCI_REG8(0x360f), 0x02 },
	{ CCI_REG8(0x3611), 0x10 },
	{ CCI_REG8(0x3612), 0x27 },
	{ CCI_REG8(0x3613), 0x33 },
	{ CCI_REG8(0x3615), 0x0c },
	{ CCI_REG8(0x3616), 0x0e },
	{ CCI_REG8(0x3641), 0x02 },
	{ CCI_REG8(0x3660), 0x82 },
	{ CCI_REG8(0x3668), 0x54 },
	{ CCI_REG8(0x3669), 0x00 },
	{ CCI_REG8(0x366a), 0x3f },
	{ CCI_REG8(0x3667), 0xa0 },
	{ CCI_REG8(0x3702), 0x40 },
	{ CCI_REG8(0x3703), 0x44 },
	{ CCI_REG8(0x3704), 0x2c },
	{ CCI_REG8(0x3705), 0x01 },
	{ CCI_REG8(0x3706), 0x15 },
	{ CCI_REG8(0x3707), 0x44 },
	{ CCI_REG8(0x3708), 0x3c },
	{ CCI_REG8(0x3709), 0x1f },
	{ CCI_REG8(0x370a), 0x27 },
	{ CCI_REG8(0x370b), 0x3c },
	{ CCI_REG8(0x3720), 0x55 },
	{ CCI_REG8(0x3722), 0x84 },
	{ CCI_REG8(0x3728), 0x40 },
	{ CCI_REG8(0x372a), 0x00 },
	{ CCI_REG8(0x372b), 0x02 },
	{ CCI_REG8(0x372e), 0x22 },
	{ CCI_REG8(0x372f), 0x90 },
	{ CCI_REG8(0x3730), 0x00 },
	{ CCI_REG8(0x3731), 0x00 },
	{ CCI_REG8(0x3732), 0x00 },
	{ CCI_REG8(0x3733), 0x00 },
	{ CCI_REG8(0x3710), 0x28 },
	{ CCI_REG8(0x3716), 0x03 },
	{ CCI_REG8(0x3718), 0x10 },
	{ CCI_REG8(0x3719), 0x08 },
	{ CCI_REG8(0x371a), 0x08 },
	{ CCI_REG8(0x371c), 0xfc },
	{ CCI_REG8(0x3748), 0x00 },
	{ CCI_REG8(0x3760), 0x13 },
	{ CCI_REG8(0x3761), 0x33 },
	{ CCI_REG8(0x3762), 0x86 },
	{ CCI_REG8(0x3763), 0x16 },
	{ CCI_REG8(0x3767), 0x24 },
	{ CCI_REG8(0x3768), 0x06 },
	{ CCI_REG8(0x3769), 0x45 },
	{ CCI_REG8(0x376c), 0x23 },
	{ CCI_REG8(0x376f), 0x80 },
	{ CCI_REG8(0x3773), 0x06 },
	{ CCI_REG8(0x3d84), 0x00 },
	{ CCI_REG8(0x3d85), 0x17 },
	{ CCI_REG8(0x3d8c), 0x73 },
	{ CCI_REG8(0x3d8d), 0xbf },
	{ CCI_REG8(0x3800), 0x00 },
	{ CCI_REG8(0x3801), 0x08 },
	{ CCI_REG8(0x3802), 0x00 },
	{ CCI_REG8(0x3803), 0x04 },
	{ CCI_REG8(0x3804), 0x10 },
	{ CCI_REG8(0x3805), 0x97 },
	{ CCI_REG8(0x3806), 0x0c },
	{ CCI_REG8(0x3807), 0x4b },
	{ CCI_REG8(0x3808), 0x08 },
	{ CCI_REG8(0x3809), 0x40 },
	{ CCI_REG8(0x380a), 0x06 },
	{ CCI_REG8(0x380b), 0x20 },
	{ CCI_REG8(0x380c), 0x09 },
	{ CCI_REG8(0x380d), 0x60 },
	{ CCI_REG8(0x380e), 0x06 },
	{ CCI_REG8(0x380f), 0x80 },
	{ CCI_REG8(0x3810), 0x00 },
	{ CCI_REG8(0x3811), 0x04 },
	{ CCI_REG8(0x3812), 0x00 },
	{ CCI_REG8(0x3813), 0x02 },
	{ CCI_REG8(0x3814), 0x31 },
	{ CCI_REG8(0x3815), 0x31 },
	{ CCI_REG8(0x3820), 0x02 },
	{ CCI_REG8(0x3821), 0x06 },
	{ CCI_REG8(0x3823), 0x00 },
	{ CCI_REG8(0x3826), 0x00 },
	{ CCI_REG8(0x3827), 0x02 },
	{ CCI_REG8(0x3834), 0x00 },
	{ CCI_REG8(0x3835), 0x1c },
	{ CCI_REG8(0x3836), 0x08 },
	{ CCI_REG8(0x3837), 0x02 },
	{ CCI_REG8(0x4000), 0xf1 },
	{ CCI_REG8(0x4001), 0x00 },
	{ CCI_REG8(0x400b), 0x0c },
	{ CCI_REG8(0x4011), 0x00 },
	{ CCI_REG8(0x401a), 0x00 },
	{ CCI_REG8(0x401b), 0x00 },
	{ CCI_REG8(0x401c), 0x00 },
	{ CCI_REG8(0x401d), 0x00 },
	{ CCI_REG8(0x4020), 0x00 },
	{ CCI_REG8(0x4021), 0xe4 },
	{ CCI_REG8(0x4022), 0x04 },
	{ CCI_REG8(0x4023), 0xd7 },
	{ CCI_REG8(0x4024), 0x05 },
	{ CCI_REG8(0x4025), 0xbc },
	{ CCI_REG8(0x4026), 0x05 },
	{ CCI_REG8(0x4027), 0xbf },
	{ CCI_REG8(0x4028), 0x00 },
	{ CCI_REG8(0x4029), 0x02 },
	{ CCI_REG8(0x402a), 0x04 },
	{ CCI_REG8(0x402b), 0x08 },
	{ CCI_REG8(0x402c), 0x02 },
	{ CCI_REG8(0x402d), 0x02 },
	{ CCI_REG8(0x402e), 0x0c },
	{ CCI_REG8(0x402f), 0x08 },
	{ CCI_REG8(0x403d), 0x2c },
	{ CCI_REG8(0x403f), 0x7f },
	{ CCI_REG8(0x4041), 0x07 },
	{ CCI_REG8(0x4500), 0x82 },
	{ CCI_REG8(0x4501), 0x3c },
	{ CCI_REG8(0x458b), 0x00 },
	{ CCI_REG8(0x459c), 0x00 },
	{ CCI_REG8(0x459d), 0x00 },
	{ CCI_REG8(0x459e), 0x00 },
	{ CCI_REG8(0x4601), 0x83 },
	{ CCI_REG8(0x4602), 0x22 },
	{ CCI_REG8(0x4603), 0x01 },
	{ CCI_REG8(0x4800), 0x24 },
	{ CCI_REG8(0x4837), 0x19 },
	{ CCI_REG8(0x4d00), 0x04 },
	{ CCI_REG8(0x4d01), 0x42 },
	{ CCI_REG8(0x4d02), 0xd1 },
	{ CCI_REG8(0x4d03), 0x90 },
	{ CCI_REG8(0x4d04), 0x66 },
	{ CCI_REG8(0x4d05), 0x65 },
	{ CCI_REG8(0x4d0b), 0x00 },
	{ CCI_REG8(0x5000), 0x0e },
	{ CCI_REG8(0x5001), 0x09 },
	{ CCI_REG8(0x5002), 0x07 },
	{ CCI_REG8(0x5013), 0x40 },
	{ CCI_REG8(0x501c), 0x00 },
	{ CCI_REG8(0x501d), 0x10 },
	{ CCI_REG8(0x510f), 0xfc },
	{ CCI_REG8(0x5110), 0xf0 },
	{ CCI_REG8(0x5111), 0x10 },
	{ CCI_REG8(0x536d), 0x02 },
	{ CCI_REG8(0x536e), 0x67 },
	{ CCI_REG8(0x536f), 0x01 },
	{ CCI_REG8(0x5370), 0x4c },
	{ CCI_REG8(0x5400), 0x00 },
	{ CCI_REG8(0x5400), 0x00 },
	{ CCI_REG8(0x5401), 0x61 },
	{ CCI_REG8(0x5402), 0x00 },
	{ CCI_REG8(0x5403), 0x00 },
	{ CCI_REG8(0x5404), 0x00 },
	{ CCI_REG8(0x5405), 0x40 },
	{ CCI_REG8(0x540c), 0x05 },
	{ CCI_REG8(0x5501), 0x00 },
	{ CCI_REG8(0x5b00), 0x00 },
	{ CCI_REG8(0x5b01), 0x00 },
	{ CCI_REG8(0x5b02), 0x01 },
	{ CCI_REG8(0x5b03), 0xff },
	{ CCI_REG8(0x5b04), 0x02 },
	{ CCI_REG8(0x5b05), 0x6c },
	{ CCI_REG8(0x5b09), 0x02 },
	{ CCI_REG8(0x5e00), 0x00 },
	{ CCI_REG8(0x5e10), 0x1c },
};

static const struct cci_reg_sequence ov13850_fullres_mode[] = {
	{ CCI_REG8(0x0300), 0x00 },
	{ CCI_REG8(0x0302), 0x32 },
	{ CCI_REG8(0x0303), 0x00 },
	{ CCI_REG8(0x3612), 0x33 },
	{ CCI_REG8(0x3614), 0x20 },
	{ CCI_REG8(0x3501), 0xc0 },
	{ CCI_REG8(0x3702), 0x40 },
	{ CCI_REG8(0x370a), 0x24 },
	{ CCI_REG8(0x372a), 0x04 },
	{ CCI_REG8(0x372f), 0xa0 },
	{ CCI_REG8(0x3801), 0x0c },
	{ CCI_REG8(0x3802), 0x00 },
	{ CCI_REG8(0x3803), 0x04 },
	{ CCI_REG8(0x3805), 0x93 },
	{ CCI_REG8(0x3806), 0x0c },
	{ CCI_REG8(0x3807), 0x4b },
	{ CCI_REG8(0x3808), 0x10 },
	{ CCI_REG8(0x3809), 0x80 },
	{ CCI_REG8(0x380a), 0x0c },
	{ CCI_REG8(0x380b), 0x40 },
	{ CCI_REG8(0x380c), 0x12 },
	{ CCI_REG8(0x380d), 0xc0 },
	{ CCI_REG8(0x380e), 0x0d },
	{ CCI_REG8(0x380f), 0x00 },
	{ CCI_REG8(0x3811), 0x04 },
	{ CCI_REG8(0x3813), 0x04 },
	{ CCI_REG8(0x3814), 0x11 },
	{ CCI_REG8(0x3815), 0x11 },
	{ CCI_REG8(0x3820), 0x00 },
	{ CCI_REG8(0x3821), 0x04 },
	{ CCI_REG8(0x3834), 0x00 },
	{ CCI_REG8(0x3836), 0x04 },
	{ CCI_REG8(0x3837), 0x01 },
	{ CCI_REG8(0x4020), 0x02 },
	{ CCI_REG8(0x4021), 0x4c },
	{ CCI_REG8(0x4022), 0x0e },
	{ CCI_REG8(0x4023), 0x37 },
	{ CCI_REG8(0x4024), 0x0f },
	{ CCI_REG8(0x4025), 0x1c },
	{ CCI_REG8(0x4026), 0x0f },
	{ CCI_REG8(0x4027), 0x1f },
	{ CCI_REG8(0x402a), 0x04 },
	{ CCI_REG8(0x402b), 0x08 },
	{ CCI_REG8(0x402c), 0x02 },
	{ CCI_REG8(0x402e), 0x0c },
	{ CCI_REG8(0x402f), 0x08 },
	{ CCI_REG8(0x4501), 0x38 },
	{ CCI_REG8(0x4601), 0x04 },
	{ CCI_REG8(0x4603), 0x00 },
	{ CCI_REG8(0x4837), 0x11 },
	{ CCI_REG8(0x5401), 0x71 },
	{ CCI_REG8(0x5405), 0x80 },
};

static const struct cci_reg_sequence ov13850_binned_mode[] = {
	{ CCI_REG8(0x0300), 0x01 },
	{ CCI_REG8(0x0302), 0x28 },
	{ CCI_REG8(0x0303), 0x00 },
	{ CCI_REG8(0x3612), 0x27 },
	{ CCI_REG8(0x3614), 0x28 },
	{ CCI_REG8(0x3501), 0x60 },
	{ CCI_REG8(0x3702), 0x40 },
	{ CCI_REG8(0x370a), 0x27 },
	{ CCI_REG8(0x3718), 0x1c },
	{ CCI_REG8(0x372a), 0x00 },
	{ CCI_REG8(0x372f), 0xa0 },
	{ CCI_REG8(0x3801), 0x00 },
	{ CCI_REG8(0x3802), 0x00 },
	{ CCI_REG8(0x3803), 0x04 },
	{ CCI_REG8(0x3805), 0x9f },
	{ CCI_REG8(0x3806), 0x0c },
	{ CCI_REG8(0x3807), 0x4b },
	{ CCI_REG8(0x3808), 0x08 },
	{ CCI_REG8(0x3809), 0x40 },
	{ CCI_REG8(0x380a), 0x06 },
	{ CCI_REG8(0x380b), 0x20 },
	{ CCI_REG8(0x380c), 0x09 },
	{ CCI_REG8(0x380d), 0x60 },
	{ CCI_REG8(0x380e), 0x0d },
	{ CCI_REG8(0x380f), 0x00 },
	{ CCI_REG8(0x3811), 0x08 },
	{ CCI_REG8(0x3813), 0x02 },
	{ CCI_REG8(0x3814), 0x31 },
	{ CCI_REG8(0x3815), 0x31 },
	{ CCI_REG8(0x3820), 0x01 },
	{ CCI_REG8(0x3821), 0x06 },
	{ CCI_REG8(0x3834), 0x00 },
	{ CCI_REG8(0x3836), 0x08 },
	{ CCI_REG8(0x3837), 0x02 },
	{ CCI_REG8(0x4020), 0x00 },
	{ CCI_REG8(0x4021), 0xe4 },
	{ CCI_REG8(0x4022), 0x04 },
	{ CCI_REG8(0x4023), 0xd7 },
	{ CCI_REG8(0x4024), 0x05 },
	{ CCI_REG8(0x4025), 0xbc },
	{ CCI_REG8(0x4026), 0x05 },
	{ CCI_REG8(0x4027), 0xbf },
	{ CCI_REG8(0x402a), 0x04 },
	{ CCI_REG8(0x402b), 0x08 },
	{ CCI_REG8(0x402c), 0x02 },
	{ CCI_REG8(0x402e), 0x0c },
	{ CCI_REG8(0x402f), 0x08 },
	{ CCI_REG8(0x4501), 0x3c },
	{ CCI_REG8(0x4601), 0x83 },
	{ CCI_REG8(0x4603), 0x01 },
	{ CCI_REG8(0x4837), 0x19 },
	{ CCI_REG8(0x5401), 0x61 },
	{ CCI_REG8(0x5405), 0x40 },
};

static int ov13850_setup_mode(struct ov13850 *ov)
{
	struct regmap *map = ov->map;
	int ret = 0;

	cci_write(map, OV13850_STREAM, 0, &ret);
	cci_write(map, OV13850_RESET, 1, &ret);
	if (ret)
		return ret;
	usleep_range(5000, 6000);

	cci_multi_reg_write(map, ov13850_common_regs,
			    ARRAY_SIZE(ov13850_common_regs), &ret);
	if (ov->mode == &ov13850_modes[0])
		cci_multi_reg_write(map, ov13850_fullres_mode,
				    ARRAY_SIZE(ov13850_fullres_mode), &ret);
	else
		cci_multi_reg_write(map, ov13850_binned_mode,
				    ARRAY_SIZE(ov13850_binned_mode), &ret);
	return ret;
}

static int ov13850_enable_streams(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state,
				  u32 pad, u64 streams_mask)
{
	struct ov13850 *ov = to_ov13850(sd);
	int ret;

	ret = pm_runtime_resume_and_get(ov->dev);
	if (ret < 0)
		return ret;

	ret = ov13850_setup_mode(ov);
	if (!ret)
		ret = __v4l2_ctrl_handler_setup(&ov->ctrls);
	if (!ret)
		ret = cci_write(ov->map, OV13850_STREAM, 1, NULL);
	if (ret)
		pm_runtime_put_sync(ov->dev);
	return ret;
}

static int ov13850_disable_streams(struct v4l2_subdev *sd,
				   struct v4l2_subdev_state *state,
				   u32 pad, u64 streams_mask)
{
	struct ov13850 *ov = to_ov13850(sd);
	int ret;

	ret = cci_write(ov->map, OV13850_STREAM, 0, NULL);
	pm_runtime_put_sync(ov->dev);
	return ret;
}

static void ov13850_fill_format(struct v4l2_mbus_framefmt *fmt,
				const struct ov13850_mode *mode)
{
	*fmt = (struct v4l2_mbus_framefmt) {
		.code = OV13850_CODE,
		.width = mode->width,
		.height = mode->height,
		.field = V4L2_FIELD_NONE,
		.colorspace = V4L2_COLORSPACE_RAW,
		.quantization = V4L2_QUANTIZATION_FULL_RANGE,
		.xfer_func = V4L2_XFER_FUNC_NONE,
	};
}

static int ov13850_init_state(struct v4l2_subdev *sd, struct v4l2_subdev_state *state)
{
	const struct ov13850 *ov = to_ov13850(sd);

	ov13850_fill_format(v4l2_subdev_state_get_format(state, 0), ov->mode);
	*v4l2_subdev_state_get_interval(state, 0) = ov13850_interval(ov->mode);
	return 0;
}

static int ov13850_set_format(struct v4l2_subdev *sd,
			      struct v4l2_subdev_state *state,
			      struct v4l2_subdev_format *fmt)
{
	struct ov13850 *ov = to_ov13850(sd);
	const struct ov13850_mode *mode;
	u32 hblank, vblank;

	if (fmt->which == V4L2_SUBDEV_FORMAT_ACTIVE &&
	    v4l2_subdev_is_streaming(sd))
		return -EBUSY;

	mode = v4l2_find_nearest_size_conditional(ov13850_modes,
						  ARRAY_SIZE(ov13850_modes),
						  width, height,
						  fmt->format.width,
						  fmt->format.height,
						  ov13850_mode_available, ov);

	ov13850_fill_format(&fmt->format, mode);
	*v4l2_subdev_state_get_format(state, fmt->pad) = fmt->format;
	*v4l2_subdev_state_get_interval(state, fmt->pad) = ov13850_interval(mode);
	if (fmt->which != V4L2_SUBDEV_FORMAT_ACTIVE)
		return 0;

	ov->mode = mode;
	hblank = mode->line_length - mode->width;
	vblank = mode->frame_length - mode->height;
	__v4l2_ctrl_s_ctrl(ov->link_freq, mode - ov13850_modes);
	__v4l2_ctrl_s_ctrl_int64(ov->pixel_rate, ov13850_pixel_rate(mode));
	__v4l2_ctrl_modify_range(ov->hblank, hblank, hblank, 1, hblank);
	__v4l2_ctrl_modify_range(ov->vblank, vblank, vblank, 1, vblank);
	__v4l2_ctrl_modify_range(ov->exposure, 1, mode->frame_length - 8, 1, 800);

	return 0;
}

static int ov13850_enum_code(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			     struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index)
		return -EINVAL;
	code->code = OV13850_CODE;
	return 0;
}

static int ov13850_enum_size(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			     struct v4l2_subdev_frame_size_enum *size)
{
	const struct ov13850 *ov = to_ov13850(sd);
	unsigned int index = size->index;
	unsigned int i;

	if (size->code != OV13850_CODE)
		return -EINVAL;

	for_each_set_bit(i, &ov->modes, ARRAY_SIZE(ov13850_modes)) {
		if (index--)
			continue;
		size->min_width = size->max_width = ov13850_modes[i].width;
		size->min_height = size->max_height = ov13850_modes[i].height;
		return 0;
	}

	return -EINVAL;
}

static int ov13850_enum_interval(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
				 struct v4l2_subdev_frame_interval_enum *fie)
{
	const struct ov13850 *ov = to_ov13850(sd);
	unsigned int i;

	if (fie->index || fie->code != OV13850_CODE)
		return -EINVAL;

	for_each_set_bit(i, &ov->modes, ARRAY_SIZE(ov13850_modes)) {
		const struct ov13850_mode *mode = &ov13850_modes[i];

		if (fie->width == mode->width && fie->height == mode->height) {
			fie->interval = ov13850_interval(mode);
			return 0;
		}
	}

	return -EINVAL;
}

static int ov13850_get_selection(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 struct v4l2_subdev_selection *sel)
{
	switch (sel->target) {
	case V4L2_SEL_TGT_NATIVE_SIZE:
		sel->r = (struct v4l2_rect) {
			.width = OV13850_NATIVE_WIDTH,
			.height = OV13850_NATIVE_HEIGHT,
		};
		return 0;
	case V4L2_SEL_TGT_CROP:
	case V4L2_SEL_TGT_CROP_BOUNDS:
	case V4L2_SEL_TGT_CROP_DEFAULT:
		sel->r = (struct v4l2_rect) {
			.left = OV13850_ACTIVE_LEFT,
			.top = OV13850_ACTIVE_TOP,
			.width = OV13850_ACTIVE_WIDTH,
			.height = OV13850_ACTIVE_HEIGHT,
		};
		return 0;
	default:
		return -EINVAL;
	}
}

static const struct v4l2_subdev_pad_ops ov13850_pad_ops = {
	.get_selection = ov13850_get_selection,
	.enum_mbus_code = ov13850_enum_code,
	.enum_frame_size = ov13850_enum_size,
	.enum_frame_interval = ov13850_enum_interval,
	.get_frame_interval = v4l2_subdev_get_frame_interval,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = ov13850_set_format,
	.enable_streams = ov13850_enable_streams,
	.disable_streams = ov13850_disable_streams,
};

static const struct v4l2_subdev_video_ops ov13850_video_ops = {
	.s_stream = v4l2_subdev_s_stream_helper,
};

static int ov13850_log_status(struct v4l2_subdev *sd)
{
	struct ov13850 *ov = to_ov13850(sd);
	u64 counters;
	int ret;

	v4l2_ctrl_subdev_log_status(sd);
	if (pm_runtime_get_if_in_use(ov->dev) <= 0)
		return 0;

	/* Read the MIPI transmitter frame and line counters in one transfer. */
	ret = cci_read(ov->map, CCI_REG32(0x4850), &counters, NULL);
	pm_runtime_put(ov->dev);
	if (!ret)
		v4l2_info(sd, "CSI-2 TX frames %u lines %u\n",
			  (u16)(counters >> 16), (u16)counters);

	return ret;
}

static const struct v4l2_subdev_core_ops ov13850_core_ops = {
	.log_status = ov13850_log_status,
};

static const struct v4l2_subdev_ops ov13850_ops = {
	.core = &ov13850_core_ops,
	.video = &ov13850_video_ops,
	.pad = &ov13850_pad_ops,
};

static const struct v4l2_subdev_internal_ops ov13850_internal_ops = {
	.init_state = ov13850_init_state,
};

static int ov13850_endpoint(struct ov13850 *ov)
{
	struct v4l2_fwnode_endpoint ep = { .bus_type = V4L2_MBUS_CSI2_DPHY };
	struct device *dev = ov->dev;
	struct fwnode_handle *node;
	int i, ret;

	node = fwnode_graph_get_next_endpoint(dev_fwnode(dev), NULL);
	if (!node)
		return -EINVAL;
	ret = v4l2_fwnode_endpoint_alloc_parse(node, &ep);
	fwnode_handle_put(node);
	if (ret)
		return ret;
	ret = -EINVAL;
	if (ep.bus.mipi_csi2.num_data_lanes != OV13850_LANES ||
	    ep.bus.mipi_csi2.clock_lane)
		goto out;
	for (i = 0; i < OV13850_LANES; i++)
		if (ep.bus.mipi_csi2.data_lanes[i] != i + 1)
			goto out;
	ret = v4l2_link_freq_to_bitmap(dev, ep.link_frequencies,
				      ep.nr_of_link_frequencies, ov13850_freqs,
				      ARRAY_SIZE(ov13850_freqs), &ov->modes);
out:
	v4l2_fwnode_endpoint_free(&ep);
	return ret;
}

static int ov13850_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct ov13850 *ov;
	__be16 id;
	int ret;

	ov = devm_kzalloc(dev, sizeof(*ov), GFP_KERNEL);
	if (!ov)
		return -ENOMEM;
	ov->dev = dev;
	ret = ov13850_endpoint(ov);
	if (ret)
		return dev_err_probe(dev, ret, "Invalid four-lane CSI-2 endpoint\n");
	ov->mode = &ov13850_modes[__ffs(ov->modes)];

	ov->map = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR(ov->map))
		return PTR_ERR(ov->map);
	ov->xclk = devm_v4l2_sensor_clk_get(dev, NULL);
	if (IS_ERR(ov->xclk))
		return dev_err_probe(dev, PTR_ERR(ov->xclk), "Missing clock\n");
	if (clk_get_rate(ov->xclk) != OV13850_XCLK)
		return dev_err_probe(dev, -EINVAL, "Expected a 24 MHz clock\n");
	ov->reset = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ov->reset))
		return dev_err_probe(dev, PTR_ERR(ov->reset), "Reset GPIO\n");
	ov->pwdn = devm_gpiod_get_optional(dev, "powerdown", GPIOD_OUT_HIGH);
	if (IS_ERR(ov->pwdn))
		return dev_err_probe(dev, PTR_ERR(ov->pwdn), "Powerdown GPIO\n");

	/* Modules with local, fixed supplies need no regulator handles. */
	if (device_property_present(dev, "dovdd-supply"))
		ov->rails[ov->num_rails++].supply = "dovdd";
	if (device_property_present(dev, "avdd-supply"))
		ov->rails[ov->num_rails++].supply = "avdd";
	if (device_property_present(dev, "dvdd-supply"))
		ov->rails[ov->num_rails++].supply = "dvdd";
	if (ov->num_rails) {
		ret = devm_regulator_bulk_get(dev, ov->num_rails, ov->rails);
		if (ret)
			return dev_err_probe(dev, ret, "Sensor supplies\n");
	}

	v4l2_i2c_subdev_init(&ov->sd, client, &ov13850_ops);
	ov->sd.internal_ops = &ov13850_internal_ops;
	ov->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	ov->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	ov->pad.flags = MEDIA_PAD_FL_SOURCE;

	ret = ov13850_power_on(dev);
	if (ret)
		return ret;
	/*
	 * An optional module can be unplugged when booting with an overlay.
	 * Use the same regmap transaction as cci_read(), but distinguish
	 * address NACK from a controller error before reporting it.
	 */
	ret = regmap_bulk_read(ov->map, CCI_REG_ADDR(OV13850_ID), &id, sizeof(id));
	ov13850_power_off(dev);
	if (ret == -ENXIO) {
		dev_info(dev, "No response at sensor address\n");
		return -ENODEV;
	}
	if (ret)
		return dev_err_probe(dev, ret, "Sensor ID read failed\n");
	if (be16_to_cpu(id) != OV13850_CHIP_ID)
		return -ENODEV;

	ret = ov13850_init_controls(ov);
	if (ret)
		goto free_ctrls;
	ret = media_entity_pads_init(&ov->sd.entity, 1, &ov->pad);
	if (ret)
		goto free_ctrls;
	ret = v4l2_subdev_init_finalize(&ov->sd);
	if (ret)
		goto cleanup_entity;

	pm_runtime_enable(dev);
	ret = v4l2_async_register_subdev_sensor(&ov->sd);
	if (!ret)
		return 0;
	pm_runtime_disable(dev);
	v4l2_subdev_cleanup(&ov->sd);
cleanup_entity:
	media_entity_cleanup(&ov->sd.entity);
free_ctrls:
	v4l2_ctrl_handler_free(&ov->ctrls);
	return ret;
}

static void ov13850_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct ov13850 *ov = to_ov13850(sd);

	v4l2_async_unregister_subdev(sd);
	pm_runtime_disable(ov->dev);
	if (!pm_runtime_status_suspended(ov->dev))
		ov13850_power_off(ov->dev);
	pm_runtime_set_suspended(ov->dev);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&ov->ctrls);
}

static DEFINE_RUNTIME_DEV_PM_OPS(ov13850_pm_ops, ov13850_power_off,
				 ov13850_power_on, NULL);

static const struct of_device_id ov13850_of_match[] = {
	{ .compatible = "ovti,ov13850" },
	{ }
};
MODULE_DEVICE_TABLE(of, ov13850_of_match);

static struct i2c_driver ov13850_driver = {
	.driver = {
		.name = "ov13850",
		.of_match_table = ov13850_of_match,
		.pm = pm_ptr(&ov13850_pm_ops),
	},
	.probe = ov13850_probe,
	.remove = ov13850_remove,
};
module_i2c_driver(ov13850_driver);

MODULE_DESCRIPTION("OmniVision OV13850 four-lane RAW10 image sensor");
MODULE_LICENSE("GPL");
