// SPDX-License-Identifier: GPL-2.0
/*
 * Driver for the HiSilicon SS928V100 on-chip T-Sensor.
 *
 * The SS928V100 provides three independent temperature sensor channels
 * located behind a single register block, one sub-block per channel with
 * a stride of 0x100.  Each channel converts the die temperature into a
 * 10-bit value in CTRL0/STATUS0.  Put the channels in continuous mode so
 * the STATUS0 registers always hold the most recent conversion result.
 */

#include <linux/bits.h>
#include <linux/err.h>
#include <linux/hwmon.h>
#include <linux/io.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/thermal.h>

/* Register offsets within a channel sub-block. */
#define TSENSOR_CTRL0			0x0
#define TSENSOR_CTRL1			0x4
#define TSENSOR_STATUS0			0x8

/*
 * Boot-time init values as used by the boot code: CTRL0 = 0xc0300000
 * (enable | continuous mode | conversion period 3) and CTRL1 = 0x8.
 * Without the period field no new conversion is started and STATUS0
 * keeps the last boot-time samples frozen.
 */
#define TSENSOR_CTRL0_CFG		0xc0300000
#define TSENSOR_CTRL1_CFG		0x8

#define TSENSOR_DATA_MASK		GENMASK(9, 0)

/* Channel layout. */
#define TSENSOR_CH_STRIDE		0x100
#define TSENSOR_NUM_CHANNELS		3

/*
 * The conversion is linear from 146 LSB (-40 C) to 864 LSB (125 C), i.e.
 * 165 C over 718 LSB.  Readings outside that window are invalid.
 */
#define TSENSOR_RAW_MIN			146
#define TSENSOR_RAW_MAX			864
#define TSENSOR_TEMP_MIN		(-40000)
#define TSENSOR_TEMP_SPAN		165000

/* Cookie handed to the thermal core so it can find the channel back. */
struct ss928v100_tsensor_channel {
	struct ss928v100_tsensor *ts;
	u32 id;
};

struct ss928v100_tsensor {
	void __iomem *base;
	/* STATUS0 read vs. channel (re)configuration. */
	struct mutex lock;
	struct ss928v100_tsensor_channel channel[TSENSOR_NUM_CHANNELS];
};

static const char * const ss928v100_tsensor_labels[TSENSOR_NUM_CHANNELS] = {
	"TSENSOR0",
	"TSENSOR1",
	"TSENSOR2",
};

static int ss928v100_tsensor_read_raw(struct ss928v100_tsensor *ts,
				      u32 channel, long *val)
{
	u32 raw;

	guard(mutex)(&ts->lock);

	raw = readl(ts->base + channel * TSENSOR_CH_STRIDE + TSENSOR_STATUS0);
	raw &= TSENSOR_DATA_MASK;
	if (raw < TSENSOR_RAW_MIN || raw > TSENSOR_RAW_MAX)
		return -EIO;

	*val = TSENSOR_TEMP_MIN +
	       (raw - TSENSOR_RAW_MIN) * TSENSOR_TEMP_SPAN /
	       (TSENSOR_RAW_MAX - TSENSOR_RAW_MIN);

	return 0;
}

static int ss928v100_tsensor_read(struct device *dev,
				  enum hwmon_sensor_types type, u32 attr,
				  int channel, long *val)
{
	struct ss928v100_tsensor *ts = dev_get_drvdata(dev);

	if (type != hwmon_temp || attr != hwmon_temp_input)
		return -EOPNOTSUPP;

	return ss928v100_tsensor_read_raw(ts, channel, val);
}

static int ss928v100_tsensor_read_string(struct device *dev,
					 enum hwmon_sensor_types type,
					 u32 attr, int channel,
					 const char **str)
{
	if (type != hwmon_temp || attr != hwmon_temp_label)
		return -EOPNOTSUPP;

	if (channel >= TSENSOR_NUM_CHANNELS)
		return -EINVAL;

	*str = ss928v100_tsensor_labels[channel];

	return 0;
}

static umode_t ss928v100_tsensor_is_visible(const void *data,
					    enum hwmon_sensor_types type,
					    u32 attr, int channel)
{
	if (type != hwmon_temp)
		return 0;

	if (attr == hwmon_temp_input || attr == hwmon_temp_label)
		return 0444;

	return 0;
}

static void ss928v100_tsensor_init(struct ss928v100_tsensor *ts)
{
	unsigned int ch;

	for (ch = 0; ch < TSENSOR_NUM_CHANNELS; ch++) {
		void __iomem *regs = ts->base + ch * TSENSOR_CH_STRIDE;

		writel(TSENSOR_CTRL0_CFG, regs + TSENSOR_CTRL0);
		writel(TSENSOR_CTRL1_CFG, regs + TSENSOR_CTRL1);
	}
}

static int ss928v100_tsensor_get_temp(struct thermal_zone_device *tz,
				      int *temp)
{
	struct ss928v100_tsensor_channel *chan = thermal_zone_device_priv(tz);
	long millideg;
	int ret;

	ret = ss928v100_tsensor_read_raw(chan->ts, chan->id, &millideg);
	if (ret)
		return ret;

	*temp = millideg;

	return 0;
}

static const struct thermal_zone_device_ops ss928v100_tsensor_thermal_ops = {
	.get_temp = ss928v100_tsensor_get_temp,
};

static const struct hwmon_ops ss928v100_tsensor_hwmon_ops = {
	.is_visible = ss928v100_tsensor_is_visible,
	.read = ss928v100_tsensor_read,
	.read_string = ss928v100_tsensor_read_string,
};

static const struct hwmon_channel_info * const ss928v100_tsensor_info[] = {
	HWMON_CHANNEL_INFO(temp,
			   HWMON_T_INPUT | HWMON_T_LABEL,
			   HWMON_T_INPUT | HWMON_T_LABEL,
			   HWMON_T_INPUT | HWMON_T_LABEL),
	NULL
};

static const struct hwmon_chip_info ss928v100_tsensor_chip_info = {
	.ops = &ss928v100_tsensor_hwmon_ops,
	.info = ss928v100_tsensor_info,
};

static int ss928v100_tsensor_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct ss928v100_tsensor *ts;
	struct device *hwmon;
	unsigned int ch;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;

	ts->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(ts->base))
		return PTR_ERR(ts->base);

	mutex_init(&ts->lock);

	ss928v100_tsensor_init(ts);

	for (ch = 0; ch < TSENSOR_NUM_CHANNELS; ch++) {
		struct ss928v100_tsensor_channel *chan = &ts->channel[ch];
		struct thermal_zone_device *tzd;

		chan->ts = ts;
		chan->id = ch;

		tzd = devm_thermal_of_zone_register(dev, ch, chan,
						    &ss928v100_tsensor_thermal_ops);
		/*
		 * Tolerate a missing thermal-zones description (or the
		 * thermal framework compiled out); the hwmon interface
		 * below stays usable in that case.
		 */
		if (IS_ERR(tzd) && PTR_ERR(tzd) == -ENODEV) {
			dev_warn(dev,
				 "no thermal zone for channel %u, only hwmon is available\n",
				 ch);
		} else if (IS_ERR(tzd)) {
			return PTR_ERR(tzd);
		}
	}

	hwmon = devm_hwmon_device_register_with_info(dev, "ss928v100_tsensor",
						     ts,
						     &ss928v100_tsensor_chip_info,
						     NULL);
	return PTR_ERR_OR_ZERO(hwmon);
}

static const struct of_device_id ss928v100_tsensor_of_match[] = {
	{ .compatible = "vendor,ss928v100-tsensor" },
	{ }
};
MODULE_DEVICE_TABLE(of, ss928v100_tsensor_of_match);

static struct platform_driver ss928v100_tsensor_driver = {
	.probe = ss928v100_tsensor_probe,
	.driver = {
		.name = "ss928v100-tsensor",
		.of_match_table = ss928v100_tsensor_of_match,
	},
};
module_platform_driver(ss928v100_tsensor_driver);

MODULE_AUTHOR("leeboby <leeboby@aliyun.com>");
MODULE_DESCRIPTION("HiSilicon SS928V100 T-Sensor driver");
MODULE_LICENSE("GPL");
