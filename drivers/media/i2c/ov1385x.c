// SPDX-License-Identifier: GPL-2.0
/*
 * OmniVision OV13850 and OV13855 image sensors.
 *
 * Register sequences and power timings are based on the Rockchip drivers:
 * Copyright (C) 2017 Fuzhou Rockchip Electronics Co., Ltd.
 * Copyright (C) 2021 Rockchip Electronics Co., Ltd.
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>

#include <media/mipi-csi2.h>
#include <media/v4l2-async.h>
#include <media/v4l2-cci.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>

#define OV1385X_REG_MODE		CCI_REG8(0x0100)
#define OV13850_REG_CHIP_REVISION	CCI_REG8(0x302a)
#define OV13850_REVISION_R2A		0xb2
#define OV1385X_REG_EXPOSURE		CCI_REG24(0x3500)
#define OV1385X_REG_VTS			CCI_REG16(0x380e)
#define OV1385X_PATTERN_ENABLE		BIT(7)
#define OV1385X_PATTERN_STYLE		GENMASK(1, 0)
#define OV1385X_VTS_MAX			0x7fff
#define OV1385X_XCLK			24000000
#define OV1385X_FORMAT			MEDIA_BUS_FMT_SBGGR10_1X10

struct ov1385x_sequence {
	const struct cci_reg_sequence *regs;
	unsigned int num_regs;
};

#define OV1385X_SEQUENCE(_regs) { .regs = (_regs), .num_regs = ARRAY_SIZE(_regs) }

struct ov1385x_mode {
	unsigned int width;
	unsigned int height;
	unsigned int pixels_per_line;
	unsigned int lines_per_frame;
	unsigned int exposure;
	struct ov1385x_sequence sequence;
	struct ov1385x_sequence lane_setup;
};

struct ov1385x_variant {
	u32 chip_id_reg;
	u32 chip_id;
	u32 pattern_reg;
	u8 lanes;
	s64 link_frequency;
	u32 gain_reg;
	unsigned int gain_min;
	unsigned int gain_max;
	unsigned int exposure_min;
	unsigned int exposure_margin;
	const struct ov1385x_mode *modes;
	unsigned int num_modes;
	struct ov1385x_sequence setup;
	struct ov1385x_sequence setup_r2a;
};

struct ov1385x {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct v4l2_ctrl_handler controls;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *exposure;

	struct regmap *regmap;
	struct clk *xclk;
	struct gpio_desc *reset;
	struct gpio_desc *powerdown;
	struct regulator_bulk_data supplies[3];
	unsigned int num_supplies;

	const struct ov1385x_variant *variant;
	const struct ov1385x_mode *mode;
	const struct ov1385x_sequence *setup;
	struct v4l2_mbus_config_mipi_csi2 csi2;
};

/* Rockchip's 24 MHz sensor register sequences. */
static const struct cci_reg_sequence ov13850_global_regs_r1a[] = {
	{ CCI_REG8(0x0103), 0x01 },
	{ CCI_REG8(0x0300), 0x00 },
	{ CCI_REG8(0x0301), 0x00 },
	{ CCI_REG8(0x0302), 0x32 },
	{ CCI_REG8(0x0303), 0x01 },
	{ CCI_REG8(0x030a), 0x00 },
	{ CCI_REG8(0x300f), 0x11 },
	{ CCI_REG8(0x3010), 0x01 },
	{ CCI_REG8(0x3011), 0x76 },
	{ CCI_REG8(0x3012), 0x21 },
	{ CCI_REG8(0x3013), 0x12 },
	{ CCI_REG8(0x3014), 0x11 },
	{ CCI_REG8(0x3015), 0xc0 },
	{ CCI_REG8(0x301f), 0x03 },
	{ CCI_REG8(0x3106), 0x00 },
	{ CCI_REG8(0x3210), 0x47 },
	{ CCI_REG8(0x3500), 0x00 },
	{ CCI_REG8(0x3501), 0x60 },
	{ CCI_REG8(0x3502), 0x00 },
	{ CCI_REG8(0x3506), 0x00 },
	{ CCI_REG8(0x3507), 0x02 },
	{ CCI_REG8(0x3508), 0x00 },
	{ CCI_REG8(0x350a), 0x00 },
	{ CCI_REG8(0x350b), 0x80 },
	{ CCI_REG8(0x350e), 0x00 },
	{ CCI_REG8(0x350f), 0x10 },
	{ CCI_REG8(0x3600), 0x40 },
	{ CCI_REG8(0x3601), 0xfc },
	{ CCI_REG8(0x3602), 0x02 },
	{ CCI_REG8(0x3603), 0x48 },
	{ CCI_REG8(0x3604), 0xa5 },
	{ CCI_REG8(0x3605), 0x9f },
	{ CCI_REG8(0x3607), 0x00 },
	{ CCI_REG8(0x360a), 0x40 },
	{ CCI_REG8(0x360b), 0x91 },
	{ CCI_REG8(0x360c), 0x49 },
	{ CCI_REG8(0x360f), 0x8a },
	{ CCI_REG8(0x3611), 0x10 },
	{ CCI_REG8(0x3612), 0x27 },
	{ CCI_REG8(0x3613), 0x33 },
	{ CCI_REG8(0x3615), 0x08 },
	{ CCI_REG8(0x3641), 0x02 },
	{ CCI_REG8(0x3660), 0x82 },
	{ CCI_REG8(0x3668), 0x54 },
	{ CCI_REG8(0x3669), 0x40 },
	{ CCI_REG8(0x3667), 0xa0 },
	{ CCI_REG8(0x3702), 0x40 },
	{ CCI_REG8(0x3703), 0x44 },
	{ CCI_REG8(0x3704), 0x2c },
	{ CCI_REG8(0x3705), 0x24 },
	{ CCI_REG8(0x3706), 0x50 },
	{ CCI_REG8(0x3707), 0x44 },
	{ CCI_REG8(0x3708), 0x3c },
	{ CCI_REG8(0x3709), 0x1f },
	{ CCI_REG8(0x370a), 0x26 },
	{ CCI_REG8(0x370b), 0x3c },
	{ CCI_REG8(0x3720), 0x66 },
	{ CCI_REG8(0x3722), 0x84 },
	{ CCI_REG8(0x3728), 0x40 },
	{ CCI_REG8(0x372a), 0x00 },
	{ CCI_REG8(0x372f), 0x90 },
	{ CCI_REG8(0x3710), 0x28 },
	{ CCI_REG8(0x3716), 0x03 },
	{ CCI_REG8(0x3718), 0x10 },
	{ CCI_REG8(0x3719), 0x08 },
	{ CCI_REG8(0x371c), 0xfc },
	{ CCI_REG8(0x3760), 0x13 },
	{ CCI_REG8(0x3761), 0x34 },
	{ CCI_REG8(0x3767), 0x24 },
	{ CCI_REG8(0x3768), 0x06 },
	{ CCI_REG8(0x3769), 0x45 },
	{ CCI_REG8(0x376c), 0x23 },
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
	{ CCI_REG8(0x380c), 0x12 },
	{ CCI_REG8(0x380d), 0xc0 },
	{ CCI_REG8(0x380e), 0x06 },
	{ CCI_REG8(0x380f), 0x80 },
	{ CCI_REG8(0x3810), 0x00 },
	{ CCI_REG8(0x3811), 0x04 },
	{ CCI_REG8(0x3812), 0x00 },
	{ CCI_REG8(0x3813), 0x02 },
	{ CCI_REG8(0x3814), 0x31 },
	{ CCI_REG8(0x3815), 0x31 },
	{ CCI_REG8(0x3820), 0x02 },
	{ CCI_REG8(0x3821), 0x05 },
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
	{ CCI_REG8(0x4022), 0x07 },
	{ CCI_REG8(0x4023), 0x5f },
	{ CCI_REG8(0x4024), 0x08 },
	{ CCI_REG8(0x4025), 0x44 },
	{ CCI_REG8(0x4026), 0x08 },
	{ CCI_REG8(0x4027), 0x47 },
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
	{ CCI_REG8(0x4500), 0x82 },
	{ CCI_REG8(0x4501), 0x38 },
	{ CCI_REG8(0x4601), 0x04 },
	{ CCI_REG8(0x4602), 0x22 },
	{ CCI_REG8(0x4603), 0x01 },
	{ CCI_REG8(0x4800), 0x24 },
	{ CCI_REG8(0x4837), 0x1b },
	{ CCI_REG8(0x4d00), 0x04 },
	{ CCI_REG8(0x4d01), 0x42 },
	{ CCI_REG8(0x4d02), 0xd1 },
	{ CCI_REG8(0x4d03), 0x90 },
	{ CCI_REG8(0x4d04), 0x66 },
	{ CCI_REG8(0x4d05), 0x65 },
	{ CCI_REG8(0x5000), 0x0e },
	{ CCI_REG8(0x5001), 0x01 },
	{ CCI_REG8(0x5002), 0x07 },
	{ CCI_REG8(0x5013), 0x40 },
	{ CCI_REG8(0x501c), 0x00 },
	{ CCI_REG8(0x501d), 0x10 },
	{ CCI_REG8(0x5242), 0x00 },
	{ CCI_REG8(0x5243), 0xb8 },
	{ CCI_REG8(0x5244), 0x00 },
	{ CCI_REG8(0x5245), 0xf9 },
	{ CCI_REG8(0x5246), 0x00 },
	{ CCI_REG8(0x5247), 0xf6 },
	{ CCI_REG8(0x5248), 0x00 },
	{ CCI_REG8(0x5249), 0xa6 },
	{ CCI_REG8(0x5300), 0xfc },
	{ CCI_REG8(0x5301), 0xdf },
	{ CCI_REG8(0x5302), 0x3f },
	{ CCI_REG8(0x5303), 0x08 },
	{ CCI_REG8(0x5304), 0x0c },
	{ CCI_REG8(0x5305), 0x10 },
	{ CCI_REG8(0x5306), 0x20 },
	{ CCI_REG8(0x5307), 0x40 },
	{ CCI_REG8(0x5308), 0x08 },
	{ CCI_REG8(0x5309), 0x08 },
	{ CCI_REG8(0x530a), 0x02 },
	{ CCI_REG8(0x530b), 0x01 },
	{ CCI_REG8(0x530c), 0x01 },
	{ CCI_REG8(0x530d), 0x0c },
	{ CCI_REG8(0x530e), 0x02 },
	{ CCI_REG8(0x530f), 0x01 },
	{ CCI_REG8(0x5310), 0x01 },
	{ CCI_REG8(0x5400), 0x00 },
	{ CCI_REG8(0x5401), 0x61 },
	{ CCI_REG8(0x5402), 0x00 },
	{ CCI_REG8(0x5403), 0x00 },
	{ CCI_REG8(0x5404), 0x00 },
	{ CCI_REG8(0x5405), 0x40 },
	{ CCI_REG8(0x540c), 0x05 },
	{ CCI_REG8(0x5b00), 0x00 },
	{ CCI_REG8(0x5b01), 0x00 },
	{ CCI_REG8(0x5b02), 0x01 },
	{ CCI_REG8(0x5b03), 0xff },
	{ CCI_REG8(0x5b04), 0x02 },
	{ CCI_REG8(0x5b05), 0x6c },
	{ CCI_REG8(0x5b09), 0x02 },
	{ CCI_REG8(0x5e00), 0x00 },
	{ CCI_REG8(0x5e10), 0x1c },
	{ CCI_REG8(0x0102), 0x01 },
};

static const struct cci_reg_sequence ov13850_global_regs_r2a[] = {
	{ CCI_REG8(0x0300), 0x01 },
	{ CCI_REG8(0x0301), 0x00 },
	{ CCI_REG8(0x0302), 0x28 },
	{ CCI_REG8(0x0303), 0x00 },
	{ CCI_REG8(0x030a), 0x00 },
	{ CCI_REG8(0x300f), 0x11 },
	{ CCI_REG8(0x3010), 0x01 },
	{ CCI_REG8(0x3011), 0x76 },
	{ CCI_REG8(0x3012), 0x21 },
	{ CCI_REG8(0x3013), 0x12 },
	{ CCI_REG8(0x3014), 0x11 },
	{ CCI_REG8(0x301f), 0x03 },
	{ CCI_REG8(0x3106), 0x00 },
	{ CCI_REG8(0x3210), 0x47 },
	{ CCI_REG8(0x3500), 0x00 },
	{ CCI_REG8(0x3501), 0x60 },
	{ CCI_REG8(0x3502), 0x00 },
	{ CCI_REG8(0x3506), 0x00 },
	{ CCI_REG8(0x3507), 0x02 },
	{ CCI_REG8(0x3508), 0x00 },
	{ CCI_REG8(0x350a), 0x00 },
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
	{ CCI_REG8(0x360c), 0x09 },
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
	{ CCI_REG8(0x3719), 0x0c },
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
	{ CCI_REG8(0x380c), 0x12 },
	{ CCI_REG8(0x380d), 0xc0 },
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
	{ CCI_REG8(0x4006), 0x04 },
	{ CCI_REG8(0x4007), 0x04 },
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
	{ CCI_REG8(0x5001), 0x01 },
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
	{ CCI_REG8(0x0102), 0x01 },
};

static const struct cci_reg_sequence ov13850_2112x1568_regs[] = {
	{ CCI_REG8(0x3612), 0x27 },
	{ CCI_REG8(0x370a), 0x26 },
	{ CCI_REG8(0x372a), 0x00 },
	{ CCI_REG8(0x372f), 0x90 },
	{ CCI_REG8(0x3801), 0x08 },
	{ CCI_REG8(0x3805), 0x97 },
	{ CCI_REG8(0x3807), 0x4b },
	{ CCI_REG8(0x3808), 0x08 },
	{ CCI_REG8(0x3809), 0x40 },
	{ CCI_REG8(0x380a), 0x06 },
	{ CCI_REG8(0x380b), 0x20 },
	{ CCI_REG8(0x380c), 0x12 },
	{ CCI_REG8(0x380d), 0xc0 },
	{ CCI_REG8(0x380e), 0x06 },
	{ CCI_REG8(0x380f), 0x80 },
	{ CCI_REG8(0x3813), 0x02 },
	{ CCI_REG8(0x3814), 0x31 },
	{ CCI_REG8(0x3815), 0x31 },
	{ CCI_REG8(0x3820), 0x02 },
	{ CCI_REG8(0x3821), 0x05 },
	{ CCI_REG8(0x3836), 0x08 },
	{ CCI_REG8(0x3837), 0x02 },
	{ CCI_REG8(0x4601), 0x04 },
	{ CCI_REG8(0x4603), 0x00 },
	{ CCI_REG8(0x4020), 0x00 },
	{ CCI_REG8(0x4021), 0xe4 },
	{ CCI_REG8(0x4022), 0x07 },
	{ CCI_REG8(0x4023), 0x5f },
	{ CCI_REG8(0x4024), 0x08 },
	{ CCI_REG8(0x4025), 0x44 },
	{ CCI_REG8(0x4026), 0x08 },
	{ CCI_REG8(0x4027), 0x47 },
	{ CCI_REG8(0x4603), 0x01 },
	{ CCI_REG8(0x5401), 0x61 },
	{ CCI_REG8(0x5405), 0x40 },
};

static const struct cci_reg_sequence ov13850_4224x3136_regs[] = {
	{ CCI_REG8(0x3612), 0x2f },
	{ CCI_REG8(0x370a), 0x24 },
	{ CCI_REG8(0x372a), 0x04 },
	{ CCI_REG8(0x372f), 0xa0 },
	{ CCI_REG8(0x3801), 0x0c },
	{ CCI_REG8(0x3805), 0x93 },
	{ CCI_REG8(0x3807), 0x4b },
	{ CCI_REG8(0x3808), 0x10 },
	{ CCI_REG8(0x3809), 0x80 },
	{ CCI_REG8(0x380a), 0x0c },
	{ CCI_REG8(0x380b), 0x40 },
	{ CCI_REG8(0x380e), 0x0d },
	{ CCI_REG8(0x380f), 0x00 },
	{ CCI_REG8(0x3813), 0x04 },
	{ CCI_REG8(0x3814), 0x11 },
	{ CCI_REG8(0x3815), 0x11 },
	{ CCI_REG8(0x3820), 0x00 },
	{ CCI_REG8(0x3821), 0x04 },
	{ CCI_REG8(0x3836), 0x04 },
	{ CCI_REG8(0x3837), 0x01 },
	{ CCI_REG8(0x4601), 0x87 },
	{ CCI_REG8(0x4603), 0x01 },
	{ CCI_REG8(0x4020), 0x02 },
	{ CCI_REG8(0x4021), 0x4c },
	{ CCI_REG8(0x4022), 0x0e },
	{ CCI_REG8(0x4023), 0x37 },
	{ CCI_REG8(0x4024), 0x0f },
	{ CCI_REG8(0x4025), 0x1c },
	{ CCI_REG8(0x4026), 0x0f },
	{ CCI_REG8(0x4027), 0x1f },
	{ CCI_REG8(0x4603), 0x00 },
	{ CCI_REG8(0x5401), 0x71 },
	{ CCI_REG8(0x5405), 0x80 },
};

static const struct cci_reg_sequence ov13855_global_regs[] = {
	{ CCI_REG8(0x0103), 0x01 },
	{ CCI_REG8(0x0300), 0x02 },
	{ CCI_REG8(0x0301), 0x00 },
	{ CCI_REG8(0x0302), 0x5a },
	{ CCI_REG8(0x0303), 0x00 },
	{ CCI_REG8(0x0304), 0x00 },
	{ CCI_REG8(0x0305), 0x01 },
	{ CCI_REG8(0x030b), 0x06 },
	{ CCI_REG8(0x030c), 0x02 },
	{ CCI_REG8(0x030d), 0x88 },
	{ CCI_REG8(0x0312), 0x11 },
	{ CCI_REG8(0x3022), 0x01 },
	{ CCI_REG8(0x3013), 0x32 },
	{ CCI_REG8(0x3016), 0x72 },
	{ CCI_REG8(0x301b), 0xf0 },
	{ CCI_REG8(0x301f), 0xd0 },
	{ CCI_REG8(0x3106), 0x15 },
	{ CCI_REG8(0x3107), 0x23 },
	{ CCI_REG8(0x3500), 0x00 },
	{ CCI_REG8(0x3501), 0x80 },
	{ CCI_REG8(0x3502), 0x00 },
	{ CCI_REG8(0x3508), 0x02 },
	{ CCI_REG8(0x3509), 0x00 },
	{ CCI_REG8(0x350a), 0x00 },
	{ CCI_REG8(0x350e), 0x00 },
	{ CCI_REG8(0x3510), 0x00 },
	{ CCI_REG8(0x3511), 0x02 },
	{ CCI_REG8(0x3512), 0x00 },
	{ CCI_REG8(0x3600), 0x2b },
	{ CCI_REG8(0x3601), 0x52 },
	{ CCI_REG8(0x3602), 0x60 },
	{ CCI_REG8(0x3612), 0x05 },
	{ CCI_REG8(0x3613), 0xa4 },
	{ CCI_REG8(0x3620), 0x80 },
	{ CCI_REG8(0x3621), 0x10 },
	{ CCI_REG8(0x3622), 0x30 },
	{ CCI_REG8(0x3624), 0x1c },
	{ CCI_REG8(0x3640), 0x10 },
	{ CCI_REG8(0x3641), 0x70 },
	{ CCI_REG8(0x3661), 0x80 },
	{ CCI_REG8(0x3662), 0x12 },
	{ CCI_REG8(0x3664), 0x73 },
	{ CCI_REG8(0x3665), 0xa7 },
	{ CCI_REG8(0x366e), 0xff },
	{ CCI_REG8(0x366f), 0xf4 },
	{ CCI_REG8(0x3674), 0x00 },
	{ CCI_REG8(0x3679), 0x0c },
	{ CCI_REG8(0x367f), 0x01 },
	{ CCI_REG8(0x3680), 0x0c },
	{ CCI_REG8(0x3681), 0x50 },
	{ CCI_REG8(0x3682), 0x50 },
	{ CCI_REG8(0x3683), 0xa9 },
	{ CCI_REG8(0x3684), 0xa9 },
	{ CCI_REG8(0x3709), 0x5f },
	{ CCI_REG8(0x3714), 0x24 },
	{ CCI_REG8(0x371a), 0x3e },
	{ CCI_REG8(0x3737), 0x04 },
	{ CCI_REG8(0x3738), 0xcc },
	{ CCI_REG8(0x3739), 0x12 },
	{ CCI_REG8(0x373d), 0x26 },
	{ CCI_REG8(0x3764), 0x20 },
	{ CCI_REG8(0x3765), 0x20 },
	{ CCI_REG8(0x37a1), 0x36 },
	{ CCI_REG8(0x37a8), 0x3b },
	{ CCI_REG8(0x37ab), 0x31 },
	{ CCI_REG8(0x37c2), 0x04 },
	{ CCI_REG8(0x37c3), 0xf1 },
	{ CCI_REG8(0x37c5), 0x00 },
	{ CCI_REG8(0x37d8), 0x03 },
	{ CCI_REG8(0x37d9), 0x0c },
	{ CCI_REG8(0x37da), 0xc2 },
	{ CCI_REG8(0x37dc), 0x02 },
	{ CCI_REG8(0x37e0), 0x00 },
	{ CCI_REG8(0x37e1), 0x0a },
	{ CCI_REG8(0x37e2), 0x14 },
	{ CCI_REG8(0x37e3), 0x04 },
	{ CCI_REG8(0x37e4), 0x2a },
	{ CCI_REG8(0x37e5), 0x03 },
	{ CCI_REG8(0x37e6), 0x04 },
	{ CCI_REG8(0x3800), 0x00 },
	{ CCI_REG8(0x3801), 0x00 },
	{ CCI_REG8(0x3802), 0x00 },
	{ CCI_REG8(0x3803), 0x08 },
	{ CCI_REG8(0x3804), 0x10 },
	{ CCI_REG8(0x3805), 0x9f },
	{ CCI_REG8(0x3806), 0x0c },
	{ CCI_REG8(0x3807), 0x57 },
	{ CCI_REG8(0x3808), 0x10 },
	{ CCI_REG8(0x3809), 0x80 },
	{ CCI_REG8(0x380a), 0x0c },
	{ CCI_REG8(0x380b), 0x40 },
	{ CCI_REG8(0x380c), 0x04 },
	{ CCI_REG8(0x380d), 0x62 },
	{ CCI_REG8(0x380e), 0x0c },
	{ CCI_REG8(0x380f), 0x8e },
	{ CCI_REG8(0x3811), 0x10 },
	{ CCI_REG8(0x3813), 0x08 },
	{ CCI_REG8(0x3814), 0x01 },
	{ CCI_REG8(0x3815), 0x01 },
	{ CCI_REG8(0x3816), 0x01 },
	{ CCI_REG8(0x3817), 0x01 },
	{ CCI_REG8(0x3820), 0xa8 },
	{ CCI_REG8(0x3821), 0x00 },
	{ CCI_REG8(0x3822), 0xc2 },
	{ CCI_REG8(0x3823), 0x18 },
	{ CCI_REG8(0x3826), 0x11 },
	{ CCI_REG8(0x3827), 0x1c },
	{ CCI_REG8(0x3829), 0x03 },
	{ CCI_REG8(0x3832), 0x00 },
	{ CCI_REG8(0x3c80), 0x00 },
	{ CCI_REG8(0x3c87), 0x01 },
	{ CCI_REG8(0x3c8c), 0x19 },
	{ CCI_REG8(0x3c8d), 0x1c },
	{ CCI_REG8(0x3c90), 0x00 },
	{ CCI_REG8(0x3c91), 0x00 },
	{ CCI_REG8(0x3c92), 0x00 },
	{ CCI_REG8(0x3c93), 0x00 },
	{ CCI_REG8(0x3c94), 0x40 },
	{ CCI_REG8(0x3c95), 0x54 },
	{ CCI_REG8(0x3c96), 0x34 },
	{ CCI_REG8(0x3c97), 0x04 },
	{ CCI_REG8(0x3c98), 0x00 },
	{ CCI_REG8(0x3d8c), 0x73 },
	{ CCI_REG8(0x3d8d), 0xc0 },
	{ CCI_REG8(0x3f00), 0x0b },
	{ CCI_REG8(0x3f03), 0x00 },
	{ CCI_REG8(0x4001), 0xe0 },
	{ CCI_REG8(0x4008), 0x00 },
	{ CCI_REG8(0x4009), 0x0f },
	{ CCI_REG8(0x4011), 0xf0 },
	{ CCI_REG8(0x4050), 0x04 },
	{ CCI_REG8(0x4051), 0x0b },
	{ CCI_REG8(0x4052), 0x00 },
	{ CCI_REG8(0x4053), 0x80 },
	{ CCI_REG8(0x4054), 0x00 },
	{ CCI_REG8(0x4055), 0x80 },
	{ CCI_REG8(0x4056), 0x00 },
	{ CCI_REG8(0x4057), 0x80 },
	{ CCI_REG8(0x4058), 0x00 },
	{ CCI_REG8(0x4059), 0x80 },
	{ CCI_REG8(0x405e), 0x00 },
	{ CCI_REG8(0x4500), 0x07 },
	{ CCI_REG8(0x4503), 0x00 },
	{ CCI_REG8(0x450a), 0x04 },
	{ CCI_REG8(0x4809), 0x04 },
	{ CCI_REG8(0x480c), 0x12 },
	{ CCI_REG8(0x481f), 0x30 },
	{ CCI_REG8(0x4833), 0x10 },
	{ CCI_REG8(0x4837), 0x0e },
	{ CCI_REG8(0x4902), 0x01 },
	{ CCI_REG8(0x4d00), 0x03 },
	{ CCI_REG8(0x4d01), 0xc9 },
	{ CCI_REG8(0x4d02), 0xbc },
	{ CCI_REG8(0x4d03), 0xd7 },
	{ CCI_REG8(0x4d04), 0xf0 },
	{ CCI_REG8(0x4d05), 0xa2 },
	{ CCI_REG8(0x5000), 0xff },
	{ CCI_REG8(0x5001), 0x07 },
	{ CCI_REG8(0x5040), 0x39 },
	{ CCI_REG8(0x5041), 0x10 },
	{ CCI_REG8(0x5042), 0x10 },
	{ CCI_REG8(0x5043), 0x84 },
	{ CCI_REG8(0x5044), 0x62 },
	{ CCI_REG8(0x5180), 0x00 },
	{ CCI_REG8(0x5181), 0x10 },
	{ CCI_REG8(0x5182), 0x02 },
	{ CCI_REG8(0x5183), 0x0f },
	{ CCI_REG8(0x5200), 0x1b },
	{ CCI_REG8(0x520b), 0x07 },
	{ CCI_REG8(0x520c), 0x0f },
	{ CCI_REG8(0x5300), 0x04 },
	{ CCI_REG8(0x5301), 0x0c },
	{ CCI_REG8(0x5302), 0x0c },
	{ CCI_REG8(0x5303), 0x0f },
	{ CCI_REG8(0x5304), 0x00 },
	{ CCI_REG8(0x5305), 0x70 },
	{ CCI_REG8(0x5306), 0x00 },
	{ CCI_REG8(0x5307), 0x80 },
	{ CCI_REG8(0x5308), 0x00 },
	{ CCI_REG8(0x5309), 0xa5 },
	{ CCI_REG8(0x530a), 0x00 },
	{ CCI_REG8(0x530b), 0xd3 },
	{ CCI_REG8(0x530c), 0x00 },
	{ CCI_REG8(0x530d), 0xf0 },
	{ CCI_REG8(0x530e), 0x01 },
	{ CCI_REG8(0x530f), 0x10 },
	{ CCI_REG8(0x5310), 0x01 },
	{ CCI_REG8(0x5311), 0x20 },
	{ CCI_REG8(0x5312), 0x01 },
	{ CCI_REG8(0x5313), 0x20 },
	{ CCI_REG8(0x5314), 0x01 },
	{ CCI_REG8(0x5315), 0x20 },
	{ CCI_REG8(0x5316), 0x08 },
	{ CCI_REG8(0x5317), 0x08 },
	{ CCI_REG8(0x5318), 0x10 },
	{ CCI_REG8(0x5319), 0x88 },
	{ CCI_REG8(0x531a), 0x88 },
	{ CCI_REG8(0x531b), 0xa9 },
	{ CCI_REG8(0x531c), 0xaa },
	{ CCI_REG8(0x531d), 0x0a },
	{ CCI_REG8(0x5405), 0x02 },
	{ CCI_REG8(0x5406), 0x67 },
	{ CCI_REG8(0x5407), 0x01 },
	{ CCI_REG8(0x5408), 0x4a },
};

static const struct cci_reg_sequence ov13855_4224x3136_30fps_regs[] = {
	{ CCI_REG8(0x0300), 0x02 },
	{ CCI_REG8(0x0301), 0x00 },
	{ CCI_REG8(0x0302), 0x5a },
	{ CCI_REG8(0x0303), 0x00 },
	{ CCI_REG8(0x0304), 0x00 },
	{ CCI_REG8(0x0305), 0x01 },
	{ CCI_REG8(0x030b), 0x06 },
	{ CCI_REG8(0x030c), 0x02 },
	{ CCI_REG8(0x030d), 0x88 },
	{ CCI_REG8(0x0312), 0x11 },
	{ CCI_REG8(0x3022), 0x01 },
	{ CCI_REG8(0x3012), 0x40 },
	{ CCI_REG8(0x3013), 0x72 },
	{ CCI_REG8(0x3016), 0x72 },
	{ CCI_REG8(0x301b), 0xf0 },
	{ CCI_REG8(0x301f), 0xd0 },
	{ CCI_REG8(0x3106), 0x15 },
	{ CCI_REG8(0x3107), 0x23 },
	{ CCI_REG8(0x3500), 0x00 },
	{ CCI_REG8(0x3501), 0x80 },
	{ CCI_REG8(0x3502), 0x00 },
	{ CCI_REG8(0x3508), 0x02 },
	{ CCI_REG8(0x3509), 0x00 },
	{ CCI_REG8(0x350a), 0x00 },
	{ CCI_REG8(0x350e), 0x00 },
	{ CCI_REG8(0x3510), 0x00 },
	{ CCI_REG8(0x3511), 0x02 },
	{ CCI_REG8(0x3512), 0x00 },
	{ CCI_REG8(0x3600), 0x2b },
	{ CCI_REG8(0x3601), 0x52 },
	{ CCI_REG8(0x3602), 0x60 },
	{ CCI_REG8(0x3612), 0x05 },
	{ CCI_REG8(0x3613), 0xa4 },
	{ CCI_REG8(0x3620), 0x80 },
	{ CCI_REG8(0x3621), 0x10 },
	{ CCI_REG8(0x3622), 0x30 },
	{ CCI_REG8(0x3624), 0x1c },
	{ CCI_REG8(0x3640), 0x10 },
	{ CCI_REG8(0x3641), 0x70 },
	{ CCI_REG8(0x3660), 0x04 },
	{ CCI_REG8(0x3661), 0x80 },
	{ CCI_REG8(0x3662), 0x12 },
	{ CCI_REG8(0x3664), 0x73 },
	{ CCI_REG8(0x3665), 0xa7 },
	{ CCI_REG8(0x366e), 0xff },
	{ CCI_REG8(0x366f), 0xf4 },
	{ CCI_REG8(0x3674), 0x00 },
	{ CCI_REG8(0x3679), 0x0c },
	{ CCI_REG8(0x367f), 0x01 },
	{ CCI_REG8(0x3680), 0x0c },
	{ CCI_REG8(0x3681), 0x50 },
	{ CCI_REG8(0x3682), 0x50 },
	{ CCI_REG8(0x3683), 0xa9 },
	{ CCI_REG8(0x3684), 0xa9 },
	{ CCI_REG8(0x3706), 0x40 },
	{ CCI_REG8(0x3709), 0x5f },
	{ CCI_REG8(0x3714), 0x24 },
	{ CCI_REG8(0x371a), 0x3e },
	{ CCI_REG8(0x3737), 0x04 },
	{ CCI_REG8(0x3738), 0xcc },
	{ CCI_REG8(0x3739), 0x12 },
	{ CCI_REG8(0x373d), 0x26 },
	{ CCI_REG8(0x3764), 0x20 },
	{ CCI_REG8(0x3765), 0x20 },
	{ CCI_REG8(0x37a1), 0x36 },
	{ CCI_REG8(0x37a8), 0x3b },
	{ CCI_REG8(0x37ab), 0x31 },
	{ CCI_REG8(0x37c2), 0x04 },
	{ CCI_REG8(0x37c3), 0xf1 },
	{ CCI_REG8(0x37c5), 0x00 },
	{ CCI_REG8(0x37d8), 0x03 },
	{ CCI_REG8(0x37d9), 0x0c },
	{ CCI_REG8(0x37da), 0xc2 },
	{ CCI_REG8(0x37dc), 0x02 },
	{ CCI_REG8(0x37e0), 0x00 },
	{ CCI_REG8(0x37e1), 0x0a },
	{ CCI_REG8(0x37e2), 0x14 },
	{ CCI_REG8(0x37e3), 0x04 },
	{ CCI_REG8(0x37e4), 0x2a },
	{ CCI_REG8(0x37e5), 0x03 },
	{ CCI_REG8(0x37e6), 0x04 },
	{ CCI_REG8(0x3800), 0x00 },
	{ CCI_REG8(0x3801), 0x00 },
	{ CCI_REG8(0x3802), 0x00 },
	{ CCI_REG8(0x3803), 0x08 },
	{ CCI_REG8(0x3804), 0x10 },
	{ CCI_REG8(0x3805), 0x9f },
	{ CCI_REG8(0x3806), 0x0c },
	{ CCI_REG8(0x3807), 0x57 },
	{ CCI_REG8(0x3808), 0x10 },
	{ CCI_REG8(0x3809), 0x80 },
	{ CCI_REG8(0x380a), 0x0c },
	{ CCI_REG8(0x380b), 0x40 },
	{ CCI_REG8(0x380c), 0x04 },
	{ CCI_REG8(0x380d), 0x62 },
	{ CCI_REG8(0x380e), 0x0c },
	{ CCI_REG8(0x380f), 0x8e },
	{ CCI_REG8(0x3811), 0x10 },
	{ CCI_REG8(0x3813), 0x08 },
	{ CCI_REG8(0x3814), 0x01 },
	{ CCI_REG8(0x3815), 0x01 },
	{ CCI_REG8(0x3816), 0x01 },
	{ CCI_REG8(0x3817), 0x01 },
	{ CCI_REG8(0x3820), 0xa8 },
	{ CCI_REG8(0x3821), 0x00 },
	{ CCI_REG8(0x3822), 0xd2 },
	{ CCI_REG8(0x3823), 0x18 },
	{ CCI_REG8(0x3826), 0x11 },
	{ CCI_REG8(0x3827), 0x1c },
	{ CCI_REG8(0x3829), 0x03 },
	{ CCI_REG8(0x3832), 0x00 },
	{ CCI_REG8(0x3c80), 0x00 },
	{ CCI_REG8(0x3c87), 0x01 },
	{ CCI_REG8(0x3c8c), 0x19 },
	{ CCI_REG8(0x3c8d), 0x1c },
	{ CCI_REG8(0x3c90), 0x00 },
	{ CCI_REG8(0x3c91), 0x00 },
	{ CCI_REG8(0x3c92), 0x00 },
	{ CCI_REG8(0x3c93), 0x00 },
	{ CCI_REG8(0x3c94), 0x40 },
	{ CCI_REG8(0x3c95), 0x54 },
	{ CCI_REG8(0x3c96), 0x34 },
	{ CCI_REG8(0x3c97), 0x04 },
	{ CCI_REG8(0x3c98), 0x00 },
	{ CCI_REG8(0x3d8c), 0x73 },
	{ CCI_REG8(0x3d8d), 0xc0 },
	{ CCI_REG8(0x3f00), 0x0b },
	{ CCI_REG8(0x3f03), 0x00 },
	{ CCI_REG8(0x4001), 0xe0 },
	{ CCI_REG8(0x4008), 0x00 },
	{ CCI_REG8(0x4009), 0x0f },
	{ CCI_REG8(0x4011), 0xf0 },
	{ CCI_REG8(0x4017), 0x08 },
	{ CCI_REG8(0x4050), 0x04 },
	{ CCI_REG8(0x4051), 0x0b },
	{ CCI_REG8(0x4052), 0x00 },
	{ CCI_REG8(0x4053), 0x80 },
	{ CCI_REG8(0x4054), 0x00 },
	{ CCI_REG8(0x4055), 0x80 },
	{ CCI_REG8(0x4056), 0x00 },
	{ CCI_REG8(0x4057), 0x80 },
	{ CCI_REG8(0x4058), 0x00 },
	{ CCI_REG8(0x4059), 0x80 },
	{ CCI_REG8(0x405e), 0x00 },
	{ CCI_REG8(0x4500), 0x07 },
	{ CCI_REG8(0x4503), 0x00 },
	{ CCI_REG8(0x450a), 0x04 },
	{ CCI_REG8(0x4800), 0x60 },
	{ CCI_REG8(0x4809), 0x04 },
	{ CCI_REG8(0x480c), 0x12 },
	{ CCI_REG8(0x481f), 0x30 },
	{ CCI_REG8(0x4833), 0x10 },
	{ CCI_REG8(0x4837), 0x0e },
	{ CCI_REG8(0x4902), 0x01 },
	{ CCI_REG8(0x4d00), 0x03 },
	{ CCI_REG8(0x4d01), 0xc9 },
	{ CCI_REG8(0x4d02), 0xbc },
	{ CCI_REG8(0x4d03), 0xd7 },
	{ CCI_REG8(0x4d04), 0xf0 },
	{ CCI_REG8(0x4d05), 0xa2 },
	{ CCI_REG8(0x5000), 0xff },
	{ CCI_REG8(0x5001), 0x07 },
	{ CCI_REG8(0x5040), 0x39 },
	{ CCI_REG8(0x5041), 0x10 },
	{ CCI_REG8(0x5042), 0x10 },
	{ CCI_REG8(0x5043), 0x84 },
	{ CCI_REG8(0x5044), 0x62 },
	{ CCI_REG8(0x5180), 0x00 },
	{ CCI_REG8(0x5181), 0x10 },
	{ CCI_REG8(0x5182), 0x02 },
	{ CCI_REG8(0x5183), 0x0f },
	{ CCI_REG8(0x5200), 0x1b },
	{ CCI_REG8(0x520b), 0x07 },
	{ CCI_REG8(0x520c), 0x0f },
	{ CCI_REG8(0x5300), 0x04 },
	{ CCI_REG8(0x5301), 0x0c },
	{ CCI_REG8(0x5302), 0x0c },
	{ CCI_REG8(0x5303), 0x0f },
	{ CCI_REG8(0x5304), 0x00 },
	{ CCI_REG8(0x5305), 0x70 },
	{ CCI_REG8(0x5306), 0x00 },
	{ CCI_REG8(0x5307), 0x80 },
	{ CCI_REG8(0x5308), 0x00 },
	{ CCI_REG8(0x5309), 0xa5 },
	{ CCI_REG8(0x530a), 0x00 },
	{ CCI_REG8(0x530b), 0xd3 },
	{ CCI_REG8(0x530c), 0x00 },
	{ CCI_REG8(0x530d), 0xf0 },
	{ CCI_REG8(0x530e), 0x01 },
	{ CCI_REG8(0x530f), 0x10 },
	{ CCI_REG8(0x5310), 0x01 },
	{ CCI_REG8(0x5311), 0x20 },
	{ CCI_REG8(0x5312), 0x01 },
	{ CCI_REG8(0x5313), 0x20 },
	{ CCI_REG8(0x5314), 0x01 },
	{ CCI_REG8(0x5315), 0x20 },
	{ CCI_REG8(0x5316), 0x08 },
	{ CCI_REG8(0x5317), 0x08 },
	{ CCI_REG8(0x5318), 0x10 },
	{ CCI_REG8(0x5319), 0x88 },
	{ CCI_REG8(0x531a), 0x88 },
	{ CCI_REG8(0x531b), 0xa9 },
	{ CCI_REG8(0x531c), 0xaa },
	{ CCI_REG8(0x531d), 0x0a },
	{ CCI_REG8(0x5405), 0x02 },
	{ CCI_REG8(0x5406), 0x67 },
	{ CCI_REG8(0x5407), 0x01 },
	{ CCI_REG8(0x5408), 0x4a },
	{ CCI_REG8(0x0100), 0x01 },
	{ CCI_REG8(0x0100), 0x00 },
	{ CCI_REG8(0x380c), 0x04 },
	{ CCI_REG8(0x380d), 0x62 },
	{ CCI_REG8(0x0303), 0x00 },
	{ CCI_REG8(0x4837), 0x0e },
};

/*
 * The two-lane mode uses a 540 Mbit/s lane rate and 2x2 binning to
 * preserve the full field of view. 0x3016[7:5] encodes lanes minus one.
 */
static const struct cci_reg_sequence ov13855_2112x1568_2lane_regs[] = {
	{ CCI_REG8(0x0300), 0x02 },
	{ CCI_REG8(0x0301), 0x00 },
	{ CCI_REG8(0x0302), 0x5a },
	{ CCI_REG8(0x0303), 0x01 },
	{ CCI_REG8(0x0304), 0x00 },
	{ CCI_REG8(0x0305), 0x01 },
	{ CCI_REG8(0x3022), 0x01 },
	{ CCI_REG8(0x3013), 0x32 },
	{ CCI_REG8(0x3016), 0x32 },
	{ CCI_REG8(0x301b), 0xf0 },
	{ CCI_REG8(0x301f), 0xd0 },
	{ CCI_REG8(0x3106), 0x15 },
	{ CCI_REG8(0x3107), 0x23 },
	{ CCI_REG8(0x3500), 0x00 },
	{ CCI_REG8(0x3501), 0x64 },
	{ CCI_REG8(0x3502), 0x00 },
	{ CCI_REG8(0x3622), 0x30 },
	{ CCI_REG8(0x3624), 0x1c },
	{ CCI_REG8(0x3662), 0x10 },
	{ CCI_REG8(0x3709), 0x5f },
	{ CCI_REG8(0x3714), 0x28 },
	{ CCI_REG8(0x3737), 0x08 },
	{ CCI_REG8(0x3739), 0x20 },
	{ CCI_REG8(0x37a1), 0x36 },
	{ CCI_REG8(0x37a8), 0x3b },
	{ CCI_REG8(0x37ab), 0x31 },
	{ CCI_REG8(0x37c2), 0x14 },
	{ CCI_REG8(0x37d9), 0x0c },
	{ CCI_REG8(0x37e1), 0x0a },
	{ CCI_REG8(0x37e2), 0x14 },
	{ CCI_REG8(0x37e3), 0x08 },
	{ CCI_REG8(0x37e4), 0x38 },
	{ CCI_REG8(0x37e5), 0x03 },
	{ CCI_REG8(0x37e6), 0x08 },
	{ CCI_REG8(0x3800), 0x00 },
	{ CCI_REG8(0x3801), 0x00 },
	{ CCI_REG8(0x3802), 0x00 },
	{ CCI_REG8(0x3803), 0x08 },
	{ CCI_REG8(0x3804), 0x10 },
	{ CCI_REG8(0x3805), 0x9f },
	{ CCI_REG8(0x3806), 0x0c },
	{ CCI_REG8(0x3807), 0x4f },
	{ CCI_REG8(0x3808), 0x08 },
	{ CCI_REG8(0x3809), 0x40 },
	{ CCI_REG8(0x380a), 0x06 },
	{ CCI_REG8(0x380b), 0x20 },
	{ CCI_REG8(0x380c), 0x04 },
	{ CCI_REG8(0x380d), 0x62 },
	{ CCI_REG8(0x380e), 0x06 },
	{ CCI_REG8(0x380f), 0x48 },
	{ CCI_REG8(0x3811), 0x08 },
	{ CCI_REG8(0x3812), 0x00 },
	{ CCI_REG8(0x3813), 0x02 },
	{ CCI_REG8(0x3814), 0x03 },
	{ CCI_REG8(0x3815), 0x01 },
	{ CCI_REG8(0x3816), 0x03 },
	{ CCI_REG8(0x3817), 0x01 },
	{ CCI_REG8(0x3820), 0xab },
	{ CCI_REG8(0x3821), 0x00 },
	{ CCI_REG8(0x3826), 0x04 },
	{ CCI_REG8(0x3827), 0x90 },
	{ CCI_REG8(0x3829), 0x07 },
	{ CCI_REG8(0x3f03), 0x00 },
	{ CCI_REG8(0x4009), 0x0d },
	{ CCI_REG8(0x4011), 0xf0 },
	{ CCI_REG8(0x4050), 0x04 },
	{ CCI_REG8(0x4051), 0x0b },
	{ CCI_REG8(0x4500), 0x07 },
	{ CCI_REG8(0x4837), 0x1c },
	{ CCI_REG8(0x4902), 0x01 },
	{ CCI_REG8(0x4d00), 0x03 },
	{ CCI_REG8(0x4d01), 0xc9 },
	{ CCI_REG8(0x4d02), 0xbc },
	{ CCI_REG8(0x4d03), 0xd7 },
	{ CCI_REG8(0x4d04), 0xf0 },
	{ CCI_REG8(0x4d05), 0xa2 },
	{ CCI_REG8(0x5000), 0xff },
	{ CCI_REG8(0x5041), 0x10 },
	{ CCI_REG8(0x5042), 0x10 },
	{ CCI_REG8(0x5043), 0x84 },
	{ CCI_REG8(0x5044), 0x62 },
	{ CCI_REG8(0x5300), 0x04 },
	{ CCI_REG8(0x5301), 0x0c },
	{ CCI_REG8(0x5302), 0x0c },
	{ CCI_REG8(0x5303), 0x0f },
	{ CCI_REG8(0x5305), 0x70 },
	{ CCI_REG8(0x5307), 0x80 },
	{ CCI_REG8(0x5309), 0xa5 },
	{ CCI_REG8(0x530b), 0xd3 },
	{ CCI_REG8(0x5319), 0x88 },
	{ CCI_REG8(0x531a), 0x88 },
	{ CCI_REG8(0x531b), 0xa9 },
	{ CCI_REG8(0x531c), 0xaa },
	{ CCI_REG8(0x531d), 0x0a },
	{ CCI_REG8(0x5405), 0x02 },
	{ CCI_REG8(0x5406), 0x67 },
	{ CCI_REG8(0x5407), 0x01 },
	{ CCI_REG8(0x5408), 0x4a },
};

/*
 * Use the full-resolution mode's four-lane link rate with the 2x2
 * binning register sequence.  Keep the full sensor field of view.
 */
static const struct cci_reg_sequence ov13855_4lane_setup[] = {
	{ CCI_REG8(0x3016), 0x72 },
	{ CCI_REG8(0x0303), 0x00 },
	{ CCI_REG8(0x4837), 0x0e },
};

static const struct ov1385x_mode ov13850_modes[] = {
	{
		.width = 2112,
		.height = 1568,
		/* The 2x binned mode outputs one sample per two sensor clocks. */
		.pixels_per_line = 0x12c0 / 2,
		.lines_per_frame = 0x0680,
		.exposure = 0x0600,
		.sequence = OV1385X_SEQUENCE(ov13850_2112x1568_regs),
	}, {
		.width = 4224,
		.height = 3136,
		.pixels_per_line = 0x12c0,
		.lines_per_frame = 0x0d00,
		.exposure = 0x0600,
		.sequence = OV1385X_SEQUENCE(ov13850_4224x3136_regs),
	},
};

static const struct ov1385x_mode ov13855_modes[] = {
	{
		.width = 4224,
		.height = 3136,
		/* HTS is measured in groups of four pixels at this link rate. */
		.pixels_per_line = 0x0462 * 4,
		.lines_per_frame = 0x0c8e,
		.exposure = 0x0800,
		.sequence = OV1385X_SEQUENCE(ov13855_4224x3136_30fps_regs),
	}, {
		.width = 2112,
		.height = 1568,
		.pixels_per_line = 0x0462 * 4,
		/* Keep the minimum frame duration within a 30 fps request. */
		.lines_per_frame = 0x0c88,
		.exposure = 0x0600,
		.sequence = OV1385X_SEQUENCE(ov13855_2112x1568_2lane_regs),
		.lane_setup = OV1385X_SEQUENCE(ov13855_4lane_setup),
	},
};

static const struct ov1385x_mode ov13855_2lane_modes[] = {
	{
		.width = 2112,
		.height = 1568,
		.pixels_per_line = 0x0462 * 2,
		.lines_per_frame = 0x0648,
		.exposure = 0x0640,
		.sequence = OV1385X_SEQUENCE(ov13855_2112x1568_2lane_regs),
	},
};

static const struct ov1385x_variant ov13850 = {
	.chip_id_reg = CCI_REG16(0x300a),
	.chip_id = 0xd850,
	.pattern_reg = CCI_REG8(0x5e00),
	.lanes = 2,
	.link_frequency = 300000000,
	.gain_reg = CCI_REG16(0x350a),
	.gain_min = 0x10,
	.gain_max = 0xf8,
	.exposure_min = 2,
	.exposure_margin = 16,
	.modes = ov13850_modes,
	.num_modes = ARRAY_SIZE(ov13850_modes),
	.setup = OV1385X_SEQUENCE(ov13850_global_regs_r1a),
	.setup_r2a = OV1385X_SEQUENCE(ov13850_global_regs_r2a),
};

static const struct ov1385x_variant ov13855 = {
	.chip_id_reg = CCI_REG24(0x300a),
	.chip_id = 0x00d855,
	.pattern_reg = CCI_REG8(0x4503),
	.lanes = 4,
	.link_frequency = 540000000,
	.gain_reg = CCI_REG16(0x3508),
	.gain_min = 0x80,
	.gain_max = 0x7c0,
	.exposure_min = 4,
	.exposure_margin = 4,
	.modes = ov13855_modes,
	.num_modes = ARRAY_SIZE(ov13855_modes),
	.setup = OV1385X_SEQUENCE(ov13855_global_regs),
};

static const struct ov1385x_variant ov13855_2lane = {
	.chip_id_reg = CCI_REG24(0x300a),
	.chip_id = 0x00d855,
	.pattern_reg = CCI_REG8(0x4503),
	.lanes = 2,
	.link_frequency = 270000000,
	.gain_reg = CCI_REG16(0x3508),
	.gain_min = 0x80,
	.gain_max = 0x7c0,
	.exposure_min = 4,
	.exposure_margin = 4,
	.modes = ov13855_2lane_modes,
	.num_modes = ARRAY_SIZE(ov13855_2lane_modes),
	.setup = OV1385X_SEQUENCE(ov13855_global_regs),
};

static const char * const ov1385x_test_patterns[] = {
	"Disabled",
	"Vertical Color Bars Type 1",
	"Vertical Color Bars Type 2",
	"Vertical Color Bars Type 3",
	"Vertical Color Bars Type 4",
};

static struct ov1385x *to_ov1385x(struct v4l2_subdev *sd)
{
	return container_of(sd, struct ov1385x, sd);
}

static int ov1385x_power_on(struct device *dev)
{
	struct ov1385x *sensor = to_ov1385x(dev_get_drvdata(dev));
	int ret;

	ret = regulator_bulk_enable(sensor->num_supplies, sensor->supplies);
	if (ret)
		return ret;

	ret = clk_prepare_enable(sensor->xclk);
	if (ret) {
		regulator_bulk_disable(sensor->num_supplies, sensor->supplies);
		return ret;
	}

	usleep_range(1000, 2000);
	gpiod_set_value_cansleep(sensor->reset, 0);
	usleep_range(5000, 6000);
	gpiod_set_value_cansleep(sensor->powerdown, 0);
	/* Wait at least 8192 input clock cycles before the first SCCB access. */
	usleep_range(700, 1000);

	return 0;
}

static int ov1385x_power_off(struct device *dev)
{
	struct ov1385x *sensor = to_ov1385x(dev_get_drvdata(dev));

	gpiod_set_value_cansleep(sensor->powerdown, 1);
	gpiod_set_value_cansleep(sensor->reset, 1);
	clk_disable_unprepare(sensor->xclk);
	regulator_bulk_disable(sensor->num_supplies, sensor->supplies);

	return 0;
}

static int ov1385x_identify(struct ov1385x *sensor)
{
	struct device *dev = sensor->sd.dev;
	u64 id;
	int ret;

	ret = cci_read(sensor->regmap, sensor->variant->chip_id_reg, &id, NULL);
	if (ret)
		return ret;
	if (id != sensor->variant->chip_id)
		return dev_err_probe(dev, -ENODEV, "unexpected sensor ID 0x%04llx\n", id);

	sensor->setup = &sensor->variant->setup;
	if (sensor->variant->setup_r2a.num_regs) {
		ret = cci_read(sensor->regmap, OV13850_REG_CHIP_REVISION, &id, NULL);
		if (ret)
			return ret;
		if (id == OV13850_REVISION_R2A)
			sensor->setup = &sensor->variant->setup_r2a;
	}

	return 0;
}

static int ov1385x_set_control(struct v4l2_ctrl *ctrl)
{
	struct ov1385x *sensor = container_of(ctrl->handler, struct ov1385x, controls);
	struct device *dev = sensor->sd.dev;
	const struct ov1385x_variant *variant = sensor->variant;
	const struct ov1385x_mode *mode = sensor->mode;
	unsigned int vts = mode->height + sensor->vblank->val;
	int ret;

	if (ctrl->id == V4L2_CID_VBLANK)
		__v4l2_ctrl_modify_range(sensor->exposure, variant->exposure_min,
					 vts - variant->exposure_margin, 1, mode->exposure);

	ret = pm_runtime_get_if_in_use(dev);
	if (ret <= 0)
		return ret == -EINVAL ? 0 : ret;

	switch (ctrl->id) {
	case V4L2_CID_VBLANK:
		ret = cci_write(sensor->regmap, OV1385X_REG_VTS, vts, NULL);
		break;
	case V4L2_CID_EXPOSURE:
		ret = cci_write(sensor->regmap, OV1385X_REG_EXPOSURE, ctrl->val << 4, NULL);
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		ret = cci_write(sensor->regmap, variant->gain_reg, ctrl->val, NULL);
		break;
	case V4L2_CID_TEST_PATTERN:
		ret = cci_update_bits(sensor->regmap, variant->pattern_reg,
				      OV1385X_PATTERN_ENABLE | OV1385X_PATTERN_STYLE,
				      ctrl->val ? OV1385X_PATTERN_ENABLE | (ctrl->val - 1) : 0,
				      NULL);
		break;
	default:
		ret = -EINVAL;
		break;
	}
	pm_runtime_put(dev);

	return ret;
}

static const struct v4l2_ctrl_ops ov1385x_ctrl_ops = {
	.s_ctrl = ov1385x_set_control,
};

static int ov1385x_init_controls(struct ov1385x *sensor)
{
	const struct ov1385x_variant *variant = sensor->variant;
	const struct ov1385x_mode *mode = sensor->mode;
	struct v4l2_ctrl_handler *handler = &sensor->controls;
	struct v4l2_fwnode_device_properties props;
	unsigned int vblank = mode->lines_per_frame - mode->height;
	unsigned int hblank = mode->pixels_per_line - mode->width;
	s64 pixel_rate = variant->link_frequency * 2 * variant->lanes / 10;
	struct v4l2_ctrl *ctrl;
	int ret;

	ret = v4l2_fwnode_device_parse(sensor->sd.dev, &props);
	if (ret)
		return ret;

	ret = v4l2_ctrl_handler_init(handler, 9);
	if (ret)
		return ret;

	ctrl = v4l2_ctrl_new_int_menu(handler, NULL, V4L2_CID_LINK_FREQ,
				     0, 0, &variant->link_frequency);
	if (ctrl)
		ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	v4l2_ctrl_new_std(handler, NULL, V4L2_CID_PIXEL_RATE, pixel_rate, pixel_rate, 1, pixel_rate);
	sensor->hblank = v4l2_ctrl_new_std(handler, NULL, V4L2_CID_HBLANK,
					  hblank, hblank, 1, hblank);
	if (sensor->hblank)
		sensor->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	sensor->vblank = v4l2_ctrl_new_std(handler, &ov1385x_ctrl_ops, V4L2_CID_VBLANK,
					  vblank, OV1385X_VTS_MAX - mode->height, 1, vblank);
	sensor->exposure = v4l2_ctrl_new_std(handler, &ov1385x_ctrl_ops, V4L2_CID_EXPOSURE,
					    variant->exposure_min,
					    mode->lines_per_frame - variant->exposure_margin,
					    1, mode->exposure);
	v4l2_ctrl_new_std(handler, &ov1385x_ctrl_ops, V4L2_CID_ANALOGUE_GAIN,
			  variant->gain_min, variant->gain_max, 1, variant->gain_min);
	v4l2_ctrl_new_std_menu_items(handler, &ov1385x_ctrl_ops, V4L2_CID_TEST_PATTERN,
				     ARRAY_SIZE(ov1385x_test_patterns) - 1, 0, 0,
				     ov1385x_test_patterns);
	ret = v4l2_ctrl_new_fwnode_properties(handler, &ov1385x_ctrl_ops, &props);
	if (ret) {
		v4l2_ctrl_handler_free(handler);
		return ret;
	}
	sensor->sd.ctrl_handler = handler;

	return 0;
}

static void ov1385x_fill_format(struct v4l2_mbus_framefmt *fmt,
			       const struct ov1385x_mode *mode)
{
	*fmt = (struct v4l2_mbus_framefmt) {
		.width = mode->width,
		.height = mode->height,
		.code = OV1385X_FORMAT,
		.field = V4L2_FIELD_NONE,
		.colorspace = V4L2_COLORSPACE_RAW,
		.quantization = V4L2_QUANTIZATION_FULL_RANGE,
		.xfer_func = V4L2_XFER_FUNC_NONE,
	};
}

static int ov1385x_init_state(struct v4l2_subdev *sd, struct v4l2_subdev_state *state)
{
	ov1385x_fill_format(v4l2_subdev_state_get_format(state, 0),
			    &to_ov1385x(sd)->variant->modes[0]);
	return 0;
}

static int ov1385x_set_format(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			      struct v4l2_subdev_format *request)
{
	struct ov1385x *sensor = to_ov1385x(sd);
	const struct ov1385x_variant *variant = sensor->variant;
	const struct ov1385x_mode *mode;
	unsigned int hblank, vblank;

	if (request->which == V4L2_SUBDEV_FORMAT_ACTIVE && v4l2_subdev_is_streaming(sd))
		return -EBUSY;

	mode = v4l2_find_nearest_size(variant->modes, variant->num_modes,
				     width, height, request->format.width, request->format.height);
	ov1385x_fill_format(&request->format, mode);
	*v4l2_subdev_state_get_format(state, 0) = request->format;

	if (request->which == V4L2_SUBDEV_FORMAT_TRY || mode == sensor->mode)
		return 0;

	sensor->mode = mode;
	hblank = mode->pixels_per_line - mode->width;
	vblank = mode->lines_per_frame - mode->height;
	__v4l2_ctrl_modify_range(sensor->hblank, hblank, hblank, 1, hblank);
	__v4l2_ctrl_modify_range(sensor->vblank, vblank, OV1385X_VTS_MAX - mode->height, 1, vblank);
	__v4l2_ctrl_modify_range(sensor->exposure, variant->exposure_min,
				  mode->lines_per_frame - variant->exposure_margin, 1, mode->exposure);
	__v4l2_ctrl_s_ctrl(sensor->vblank, vblank);

	return 0;
}

static int ov1385x_enum_code(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			     struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index)
		return -EINVAL;

	code->code = OV1385X_FORMAT;
	return 0;
}

static int ov1385x_enum_size(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			     struct v4l2_subdev_frame_size_enum *size)
{
	const struct ov1385x_variant *variant = to_ov1385x(sd)->variant;

	if (size->index >= variant->num_modes || size->code != OV1385X_FORMAT)
		return -EINVAL;

	size->min_width = size->max_width = variant->modes[size->index].width;
	size->min_height = size->max_height = variant->modes[size->index].height;
	return 0;
}

static int ov1385x_get_mbus_config(struct v4l2_subdev *sd, unsigned int pad,
				   struct v4l2_mbus_config *config)
{
	struct ov1385x *sensor = to_ov1385x(sd);

	config->type = V4L2_MBUS_CSI2_DPHY;
	config->link_freq = sensor->variant->link_frequency;
	config->bus.mipi_csi2 = sensor->csi2;

	return 0;
}

static int ov1385x_get_frame_desc(struct v4l2_subdev *sd, unsigned int pad,
				  struct v4l2_mbus_frame_desc *desc)
{
	desc->type = V4L2_MBUS_FRAME_DESC_TYPE_CSI2;
	desc->num_entries = 1;
	desc->entry[0] = (struct v4l2_mbus_frame_desc_entry) {
		.pixelcode = OV1385X_FORMAT,
		.bus.csi2 = { .vc = 0, .dt = MIPI_CSI2_DT_RAW10 },
	};

	return 0;
}

static int ov1385x_enable_streams(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
				  u32 pad, u64 streams)
{
	struct ov1385x *sensor = to_ov1385x(sd);
	const struct ov1385x_sequence *mode = &sensor->mode->sequence;
	int ret;

	ret = pm_runtime_resume_and_get(sd->dev);
	if (ret < 0)
		return ret;

	cci_multi_reg_write(sensor->regmap, sensor->setup->regs, sensor->setup->num_regs, &ret);
	cci_multi_reg_write(sensor->regmap, mode->regs, mode->num_regs, &ret);
	if (sensor->mode->lane_setup.num_regs)
		cci_multi_reg_write(sensor->regmap, sensor->mode->lane_setup.regs,
				    sensor->mode->lane_setup.num_regs, &ret);
	if (!ret)
		ret = __v4l2_ctrl_handler_setup(&sensor->controls);
	cci_write(sensor->regmap, OV1385X_REG_MODE, 1, &ret);
	if (ret)
		pm_runtime_put(sd->dev);

	return ret;
}

static int ov1385x_disable_streams(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
				   u32 pad, u64 streams)
{
	struct ov1385x *sensor = to_ov1385x(sd);

	cci_write(sensor->regmap, OV1385X_REG_MODE, 0, NULL);
	pm_runtime_put(sd->dev);

	return 0;
}

static const struct v4l2_subdev_pad_ops ov1385x_pad_ops = {
	.enum_mbus_code = ov1385x_enum_code,
	.enum_frame_size = ov1385x_enum_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = ov1385x_set_format,
	.get_mbus_config = ov1385x_get_mbus_config,
	.get_frame_desc = ov1385x_get_frame_desc,
	.enable_streams = ov1385x_enable_streams,
	.disable_streams = ov1385x_disable_streams,
};

static const struct v4l2_subdev_video_ops ov1385x_video_ops = {
	.s_stream = v4l2_subdev_s_stream_helper,
};

static const struct v4l2_subdev_ops ov1385x_ops = {
	.pad = &ov1385x_pad_ops,
	.video = &ov1385x_video_ops,
};

static const struct v4l2_subdev_internal_ops ov1385x_internal_ops = {
	.init_state = ov1385x_init_state,
};

static int ov1385x_parse_endpoint(struct ov1385x *sensor, bool connector)
{
	struct device *dev = sensor->sd.dev;
	struct v4l2_fwnode_endpoint bus = { .bus_type = V4L2_MBUS_CSI2_DPHY };
	struct fwnode_handle *endpoint;
	unsigned int i;
	int ret;

	endpoint = fwnode_graph_get_next_endpoint(dev_fwnode(dev), NULL);
	if (!endpoint)
		return dev_err_probe(dev, -EINVAL, "missing CSI-2 endpoint\n");

	ret = v4l2_fwnode_endpoint_alloc_parse(endpoint, &bus);
	fwnode_handle_put(endpoint);
	if (ret)
		return dev_err_probe(dev, ret, "invalid CSI-2 endpoint\n");

	if (sensor->variant == &ov13855 && bus.bus.mipi_csi2.num_data_lanes == 2)
		sensor->variant = &ov13855_2lane;

	for (i = 0; i < bus.nr_of_link_frequencies; i++)
		if (bus.link_frequencies[i] == sensor->variant->link_frequency)
			break;

	if ((connector ? bus.bus.mipi_csi2.num_data_lanes < sensor->variant->lanes :
	     bus.bus.mipi_csi2.num_data_lanes != sensor->variant->lanes) ||
	    (!connector && bus.nr_of_link_frequencies != 1) ||
	    i == bus.nr_of_link_frequencies) {
		ret = dev_err_probe(dev, -EINVAL, "unsupported CSI-2 lanes or link frequency\n");
	} else {
		sensor->csi2 = bus.bus.mipi_csi2;
		sensor->csi2.num_data_lanes = sensor->variant->lanes;
	}

	v4l2_fwnode_endpoint_free(&bus);
	return ret;
}

static int ov1385x_get_resources(struct ov1385x *sensor)
{
	struct device *dev = sensor->sd.dev;
	int ret;

	sensor->xclk = devm_v4l2_sensor_clk_get(dev, NULL);
	if (IS_ERR(sensor->xclk))
		return dev_err_probe(dev, PTR_ERR(sensor->xclk), "could not get external clock\n");
	if (clk_get_rate(sensor->xclk) != OV1385X_XCLK)
		return dev_err_probe(dev, -EINVAL, "external clock must be 24 MHz\n");

	sensor->reset = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(sensor->reset))
		return dev_err_probe(dev, PTR_ERR(sensor->reset), "could not get reset GPIO\n");
	sensor->powerdown = devm_gpiod_get_optional(dev, "powerdown", GPIOD_OUT_HIGH);
	if (IS_ERR(sensor->powerdown))
		return dev_err_probe(dev, PTR_ERR(sensor->powerdown), "could not get powerdown GPIO\n");

	if (device_property_present(dev, "vdd-supply")) {
		sensor->supplies[0].supply = "vdd";
		sensor->num_supplies = 1;
	} else {
		sensor->supplies[0].supply = "dovdd";
		sensor->supplies[1].supply = "avdd";
		sensor->supplies[2].supply = "dvdd";
		sensor->num_supplies = ARRAY_SIZE(sensor->supplies);
	}
	ret = devm_regulator_bulk_get(dev, sensor->num_supplies, sensor->supplies);
	return ret ? dev_err_probe(dev, ret, "could not get power supplies\n") : 0;
}

static int ov1385x_register_with_lens(struct v4l2_subdev *sd,
				      struct fwnode_handle *lens)
{
	struct v4l2_async_connection *asc;
	struct v4l2_async_notifier *notifier;
	int ret;

	notifier = kzalloc_obj(*notifier);
	if (!notifier)
		return -ENOMEM;

	v4l2_async_subdev_nf_init(notifier, sd);
	asc = v4l2_async_nf_add_fwnode(notifier, lens, struct v4l2_async_connection);
	if (IS_ERR(asc)) {
		ret = PTR_ERR(asc);
		goto cleanup;
	}

	ret = v4l2_async_nf_register(notifier);
	if (ret)
		goto cleanup;

	ret = v4l2_async_register_subdev(sd);
	if (ret) {
		v4l2_async_nf_unregister(notifier);
		goto cleanup;
	}

	sd->subdev_notifier = notifier;
	return 0;

cleanup:
	v4l2_async_nf_cleanup(notifier);
	kfree(notifier);
	return ret;
}

static int ov1385x_register(struct ov1385x *sensor, bool connector,
			    struct device_node *lens)
{
	struct device *dev = sensor->sd.dev;
	int ret;

	sensor->sd.internal_ops = &ov1385x_internal_ops;
	sensor->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	sensor->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	sensor->pad.flags = MEDIA_PAD_FL_SOURCE;

	ret = ov1385x_parse_endpoint(sensor, connector);
	if (ret)
		return ret;
	sensor->mode = &sensor->variant->modes[0];

	ret = ov1385x_init_controls(sensor);
	if (ret)
		return ret;
	ret = media_entity_pads_init(&sensor->sd.entity, 1, &sensor->pad);
	if (ret)
		goto free_controls;
	sensor->sd.state_lock = sensor->controls.lock;
	ret = v4l2_subdev_init_finalize(&sensor->sd);
	if (ret)
		goto cleanup_entity;

	ret = ov1385x_power_on(dev);
	if (ret)
		goto cleanup_subdev;
	ret = ov1385x_identify(sensor);
	if (ret)
		goto power_off;

	pm_runtime_set_active(dev);
	pm_runtime_get_noresume(dev);
	pm_runtime_enable(dev);
	if (lens)
		ret = ov1385x_register_with_lens(&sensor->sd, of_fwnode_handle(lens));
	else if (connector)
		ret = v4l2_async_register_subdev(&sensor->sd);
	else
		ret = v4l2_async_register_subdev_sensor(&sensor->sd);
	if (ret)
		goto disable_pm;
	pm_runtime_put(dev);

	return 0;

disable_pm:
	pm_runtime_disable(dev);
	pm_runtime_put_noidle(dev);
	pm_runtime_set_suspended(dev);
power_off:
	ov1385x_power_off(dev);
cleanup_subdev:
	v4l2_subdev_cleanup(&sensor->sd);
cleanup_entity:
	media_entity_cleanup(&sensor->sd.entity);
free_controls:
	v4l2_ctrl_handler_free(&sensor->controls);

	return ret;
}

static void ov1385x_unregister(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);

	v4l2_async_unregister_subdev(sd);
	pm_runtime_disable(dev);
	if (!pm_runtime_status_suspended(dev))
		ov1385x_power_off(dev);
	pm_runtime_set_suspended(dev);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(sd->ctrl_handler);
}

static int ov1385x_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct ov1385x *sensor;
	int ret;

	sensor = devm_kzalloc(dev, sizeof(*sensor), GFP_KERNEL);
	if (!sensor)
		return -ENOMEM;

	v4l2_i2c_subdev_init(&sensor->sd, client, &ov1385x_ops);
	sensor->variant = i2c_get_match_data(client);
	if (!sensor->variant)
		return -ENODEV;
	sensor->regmap = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR(sensor->regmap))
		return PTR_ERR(sensor->regmap);

	ret = ov1385x_get_resources(sensor);
	if (ret)
		return ret;

	return ov1385x_register(sensor, false, NULL);
}

static void ov1385x_remove(struct i2c_client *client)
{
	ov1385x_unregister(&client->dev);
}

static void ov1385x_release_client(void *data)
{
	i2c_unregister_device(data);
}

static struct i2c_client *ov1385x_detect(struct ov1385x *sensor,
					struct i2c_adapter *adapter)
{
	static const struct {
		u16 addr;
		const struct ov1385x_variant *variant;
	} candidates[] = {
		{ 0x10, &ov13850 },
		{ 0x36, &ov13855 },
	};
	struct device *dev = sensor->sd.dev;
	struct i2c_client *client;
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(candidates); i++) {
		u64 id;

		client = i2c_new_dummy_device(adapter, candidates[i].addr);
		if (IS_ERR(client)) {
			if (PTR_ERR(client) != -EBUSY)
				return client;
			continue;
		}

		sensor->regmap = devm_cci_regmap_init_i2c(client, 16);
		if (IS_ERR(sensor->regmap)) {
			i2c_unregister_device(client);
			return ERR_CAST(sensor->regmap);
		}

		sensor->variant = candidates[i].variant;
		ret = cci_read(sensor->regmap, sensor->variant->chip_id_reg, &id, NULL);
		if (!ret && id == sensor->variant->chip_id) {
			ret = devm_add_action_or_reset(dev, ov1385x_release_client, client);
			return ret ? ERR_PTR(ret) : client;
		}

		i2c_unregister_device(client);
		if (ret && ret != -ENXIO && ret != -EREMOTEIO)
			return ERR_PTR(ret);
	}

	return ERR_PTR(-ENODEV);
}

/* The lens and sensor share the same adapter but use different addresses. */
static struct device_node *ov1385x_connector_lens(struct ov1385x *sensor,
						  struct i2c_adapter *adapter)
{
	struct device *dev = sensor->sd.dev;
	struct device_node *peer __free(device_node) =
		of_parse_phandle(dev->of_node, "xunlong,shared-i2c-port", 0);
	struct device_node *lens __free(device_node) = NULL;
	struct i2c_board_info info = { .addr = 0x0c };
	struct i2c_client *client;
	u8 position[2];
	struct i2c_msg probe = {
		.addr = info.addr,
		.flags = I2C_M_RD,
		.len = sizeof(position),
		.buf = position,
	};

	if (peer && of_device_is_available(peer))
		return NULL;

	if (sensor->variant == &ov13850) {
		lens = of_get_child_by_name(dev->of_node, "lens-vm149c");
		strscpy(info.type, "vm149c");
	} else {
		lens = of_get_child_by_name(dev->of_node, "lens-dw9714");
		strscpy(info.type, "dw9714");
	}
	if (!lens || i2c_transfer(adapter, &probe, 1) != 1)
		return NULL;

	info.fwnode = of_fwnode_handle(lens);
	client = i2c_new_client_device(adapter, &info);
	if (IS_ERR(client)) {
		dev_warn(dev, "could not register lens: %pe\n", client);
		return NULL;
	}
	if (devm_add_action_or_reset(dev, ov1385x_release_client, client))
		return NULL;

	return no_free_ptr(lens);
}

static DEFINE_MUTEX(ov1385x_connector_lock);

static int ov1385x_connector_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *bus __free(device_node) =
		of_parse_phandle(dev->of_node, "i2c-parent", 0);
	struct device_node *lens __free(device_node) = NULL;
	struct i2c_adapter *adapter;
	struct i2c_client *client;
	struct ov1385x *sensor;
	int ret;

	if (!bus)
		return -EINVAL;
	adapter = of_get_i2c_adapter_by_node(bus);
	if (!adapter)
		return -EPROBE_DEFER;

	sensor = devm_kzalloc(dev, sizeof(*sensor), GFP_KERNEL);
	if (!sensor) {
		ret = -ENOMEM;
		goto put_adapter;
	}

	v4l2_subdev_init(&sensor->sd, &ov1385x_ops);
	sensor->sd.dev = dev;
	platform_set_drvdata(pdev, &sensor->sd);
	ret = ov1385x_get_resources(sensor);
	if (ret)
		goto put_adapter;

	mutex_lock(&ov1385x_connector_lock);
	ret = ov1385x_power_on(dev);
	if (ret)
		goto unlock;

	client = ov1385x_detect(sensor, adapter);
	if (!IS_ERR(client))
		lens = ov1385x_connector_lens(sensor, adapter);
	ov1385x_power_off(dev);
	if (IS_ERR(client)) {
		ret = dev_err_probe(dev, PTR_ERR(client), "no supported camera responded\n");
		goto unlock;
	}

	v4l2_i2c_subdev_set_name(&sensor->sd, client, "ov1385x", NULL);
	ret = ov1385x_register(sensor, true, lens);

unlock:
	mutex_unlock(&ov1385x_connector_lock);
put_adapter:
	i2c_put_adapter(adapter);
	return ret;
}

static void ov1385x_connector_remove(struct platform_device *pdev)
{
	ov1385x_unregister(&pdev->dev);
}

static DEFINE_RUNTIME_DEV_PM_OPS(ov1385x_pm_ops, ov1385x_power_off, ov1385x_power_on, NULL);

static const struct of_device_id ov1385x_of_match[] = {
	{ .compatible = "ovti,ov13850", .data = &ov13850 },
	{ .compatible = "ovti,ov13855", .data = &ov13855 },
	{ }
};
MODULE_DEVICE_TABLE(of, ov1385x_of_match);

static struct i2c_driver ov1385x_driver = {
	.driver = {
		.name = "ov1385x",
		.of_match_table = ov1385x_of_match,
		.pm = pm_ptr(&ov1385x_pm_ops),
	},
	.probe = ov1385x_probe,
	.remove = ov1385x_remove,
};
static const struct of_device_id ov1385x_connector_match[] = {
	{ .compatible = "xunlong,orangepi-5-camera-connector" },
	{ }
};
MODULE_DEVICE_TABLE(of, ov1385x_connector_match);

static struct platform_driver ov1385x_connector_driver = {
	.driver = {
		.name = "opi5-camera-connector",
		.of_match_table = ov1385x_connector_match,
		.pm = pm_ptr(&ov1385x_pm_ops),
	},
	.probe = ov1385x_connector_probe,
	.remove = ov1385x_connector_remove,
};

static int __init ov1385x_init(void)
{
	int ret;

	ret = i2c_add_driver(&ov1385x_driver);
	if (ret)
		return ret;

	ret = platform_driver_register(&ov1385x_connector_driver);
	if (ret)
		i2c_del_driver(&ov1385x_driver);

	return ret;
}

static void __exit ov1385x_exit(void)
{
	platform_driver_unregister(&ov1385x_connector_driver);
	i2c_del_driver(&ov1385x_driver);
}
module_init(ov1385x_init);
module_exit(ov1385x_exit);

MODULE_DESCRIPTION("OmniVision OV13850/OV13855 image sensor driver");
MODULE_LICENSE("GPL");
