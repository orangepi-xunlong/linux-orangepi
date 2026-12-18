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
#include <media/v4l2-ctrls.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>

#define OV13850_STREAM		CCI_REG8(0x0100)
#define OV13850_RESET		CCI_REG8(0x0103)
#define OV13850_ID		CCI_REG16(0x300a)
#define OV13850_CHIP_ID		0xd850
#define OV13850_LANE_CTL	CCI_REG8(0x3012)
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
#define OV13850_WIDTH		(OV13850_ACTIVE_WIDTH / 2)
#define OV13850_HEIGHT		(OV13850_ACTIVE_HEIGHT / 2)
#define OV13850_WINDOW_OFFSET	2
#define OV13850_MARGIN		(2 * OV13850_WINDOW_OFFSET)
#define OV13850_HTS		4800
#define OV13850_VTS		3334
#define OV13850_XCLK		24000000
#define OV13850_LINK_FREQ	300000000
#define OV13850_LANES		4
#define OV13850_RATE		(OV13850_LINK_FREQ * 2ULL * OV13850_LANES / 10)
#define OV13850_LINE_LEN	(OV13850_HTS / 2)

static const s64 ov13850_freqs[] = { OV13850_LINK_FREQ };
static const char * const ov13850_patterns[] = { "Disabled", "Color Bars" };

struct ov13850 {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct v4l2_ctrl_handler ctrls;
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
	const int hblank = OV13850_LINE_LEN - OV13850_WIDTH;
	const int vblank = OV13850_VTS - OV13850_HEIGHT;
	struct v4l2_ctrl *ctrl;

	v4l2_ctrl_handler_init(h, 7);
	ctrl = v4l2_ctrl_new_int_menu(h, NULL, V4L2_CID_LINK_FREQ, 0, 0,
				      ov13850_freqs);
	if (ctrl)
		ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	v4l2_ctrl_new_std(h, NULL, V4L2_CID_PIXEL_RATE, OV13850_RATE,
			  OV13850_RATE, 1, OV13850_RATE);
	ctrl = v4l2_ctrl_new_std(h, NULL, V4L2_CID_HBLANK, hblank, hblank, 1, hblank);
	if (ctrl)
		ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	ctrl = v4l2_ctrl_new_std(h, NULL, V4L2_CID_VBLANK, vblank, vblank, 1, vblank);
	if (ctrl)
		ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	v4l2_ctrl_new_std(h, ops, V4L2_CID_EXPOSURE, 1, OV13850_VTS - 8, 1, 800);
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

static int ov13850_setup_mode(struct ov13850 *ov)
{
	struct regmap *map = ov->map;
	int ret;

	ret = cci_write(map, OV13850_RESET, 1, NULL);
	if (ret)
		return ret;
	usleep_range(5000, 6000);

	/* PLL1: 24 MHz x 25 = 600 Mbit/s per lane, RAW10. */
	cci_write(map, CCI_REG8(0x0300), 0, &ret);
	cci_write(map, CCI_REG16(0x0301), 25, &ret);
	cci_write(map, CCI_REG8(0x0303), 0, &ret);
	cci_write(map, CCI_REG8(0x0304), 3, &ret);
	cci_write(map, CCI_REG8(0x030a), 0, &ret);

	/* PLL2: 24 MHz x 40 / 4 / 2 = 120 MHz, two pixels per tick. */
	cci_update_bits(map, CCI_REG8(0x3611), GENMASK(3, 0), 0, &ret);
	cci_update_bits(map, CCI_REG8(0x3612), GENMASK(6, 0), 0x23, &ret);
	cci_write(map, CCI_REG8(0x3613), 0x33, &ret);
	cci_write(map, CCI_REG8(0x3614), 40, &ret);
	cci_update_bits(map, CCI_REG8(0x3615), GENMASK(1, 0), 0, &ret);
	cci_write(map, OV13850_LANE_CTL, (OV13850_LANES << 4) | BIT(0), &ret);
	cci_update_bits(map, CCI_REG8(0x3015), GENMASK(7, 3), 0, &ret);
	cci_write(map, CCI_REG8(0x4837),
		  DIV_ROUND_CLOSEST(4000000000U, OV13850_LINK_FREQ), &ret);

	/*
	 * The reset window can be smaller than the requested binned image.
	 * End positions are inclusive. Keep two binned pixels on each side
	 * for the output window offset.
	 */
	cci_write(map, CCI_REG16(0x3800), OV13850_ACTIVE_LEFT - OV13850_MARGIN, &ret);
	cci_write(map, CCI_REG16(0x3802), OV13850_ACTIVE_TOP - OV13850_MARGIN, &ret);
	cci_write(map, CCI_REG16(0x3804),
		  OV13850_ACTIVE_LEFT + OV13850_ACTIVE_WIDTH + OV13850_MARGIN - 1, &ret);
	cci_write(map, CCI_REG16(0x3806),
		  OV13850_ACTIVE_TOP + OV13850_ACTIVE_HEIGHT + OV13850_MARGIN - 1, &ret);
	cci_write(map, CCI_REG16(0x3808), OV13850_WIDTH, &ret);
	cci_write(map, CCI_REG16(0x380a), OV13850_HEIGHT, &ret);
	cci_write(map, CCI_REG16(0x380c), OV13850_HTS, &ret);
	cci_write(map, CCI_REG16(0x380e), OV13850_VTS, &ret);
	cci_write(map, CCI_REG16(0x3810), OV13850_WINDOW_OFFSET, &ret);
	cci_write(map, CCI_REG16(0x3812), OV13850_WINDOW_OFFSET, &ret);
	cci_write(map, CCI_REG8(0x3814), 0x31, &ret);
	cci_write(map, CCI_REG8(0x3815), 0x31, &ret);
	cci_update_bits(map, CCI_REG8(0x3820), GENMASK(1, 0), 3, &ret);
	cci_update_bits(map, CCI_REG8(0x3821), BIT(0), BIT(0), &ret);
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

static const struct v4l2_fract ov13850_interval = {
	.numerator = OV13850_LINE_LEN * OV13850_VTS,
	.denominator = OV13850_RATE,
};

static int ov13850_init_state(struct v4l2_subdev *sd, struct v4l2_subdev_state *state)
{
	struct v4l2_mbus_framefmt *fmt = v4l2_subdev_state_get_format(state, 0);

	*fmt = (struct v4l2_mbus_framefmt) {
		.code = OV13850_CODE,
		.width = OV13850_WIDTH,
		.height = OV13850_HEIGHT,
		.field = V4L2_FIELD_NONE,
		.colorspace = V4L2_COLORSPACE_RAW,
		.quantization = V4L2_QUANTIZATION_FULL_RANGE,
		.xfer_func = V4L2_XFER_FUNC_NONE,
	};
	*v4l2_subdev_state_get_interval(state, 0) = ov13850_interval;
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
	if (size->index || size->code != OV13850_CODE)
		return -EINVAL;
	size->min_width = size->max_width = OV13850_WIDTH;
	size->min_height = size->max_height = OV13850_HEIGHT;
	return 0;
}

static int ov13850_enum_interval(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 struct v4l2_subdev_frame_interval_enum *fie)
{
	if (fie->index || fie->code != OV13850_CODE || fie->width != OV13850_WIDTH ||
	    fie->height != OV13850_HEIGHT)
		return -EINVAL;
	fie->interval = ov13850_interval;
	return 0;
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
	.set_fmt = v4l2_subdev_get_fmt,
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

static int ov13850_endpoint(struct device *dev)
{
	struct v4l2_fwnode_endpoint ep = { .bus_type = V4L2_MBUS_CSI2_DPHY };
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
	for (i = 0; i < ep.nr_of_link_frequencies; i++)
		if (ep.link_frequencies[i] == OV13850_LINK_FREQ)
			ret = 0;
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

	ret = ov13850_endpoint(dev);
	if (ret)
		return dev_err_probe(dev, ret, "Expected four lanes at 300 MHz\n");
	ov = devm_kzalloc(dev, sizeof(*ov), GFP_KERNEL);
	if (!ov)
		return -ENOMEM;
	ov->dev = dev;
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
