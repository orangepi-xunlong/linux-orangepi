// SPDX-License-Identifier: GPL-2.0

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/kmod.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/unaligned.h>

struct opi_cm5_sensor {
	const char *name;
	u16 address;
	u16 id_register;
	u16 id;
};

static const struct opi_cm5_sensor opi_cm5_sensors[] = {
	{ "imx219", 0x10, 0x0000, 0x0219 },
	{ "ov5647", 0x36, 0x300a, 0x5647 },
};

static const struct opi_cm5_sensor *opi_cm5_find_sensor(struct i2c_adapter *adapter)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(opi_cm5_sensors); i++) {
		const struct opi_cm5_sensor *sensor = &opi_cm5_sensors[i];
		struct i2c_client *client;
		u8 addr[2], id[2];
		struct i2c_msg msgs[] = {
			{ .addr = sensor->address, .len = sizeof(addr), .buf = addr },
			{ .addr = sensor->address, .flags = I2C_M_RD,
			  .len = sizeof(id), .buf = id },
		};
		int ret;

		client = i2c_new_dummy_device(adapter, sensor->address);
		if (IS_ERR(client)) {
			if (PTR_ERR(client) == -EBUSY)
				continue;
			return ERR_CAST(client);
		}

		put_unaligned_be16(sensor->id_register, addr);
		ret = i2c_transfer(adapter, msgs, ARRAY_SIZE(msgs));
		i2c_unregister_device(client);
		if (ret == ARRAY_SIZE(msgs) && get_unaligned_be16(id) == sensor->id)
			return sensor;
		if (ret < 0 && ret != -ENXIO && ret != -EREMOTEIO)
			return ERR_PTR(ret);
	}

	return ERR_PTR(-ENODEV);
}

static void opi_cm5_unregister_sensor(void *data)
{
	i2c_unregister_device(data);
}

static int opi_cm5_camera_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *bus __free(device_node) =
		of_parse_phandle(dev->of_node, "i2c-parent", 0);
	struct i2c_board_info info = {};
	const struct opi_cm5_sensor *sensor;
	struct i2c_adapter *adapter;
	struct regulator *vdd;
	struct i2c_client *client;
	struct gpio_desc *enable;
	int ret;

	if (!bus)
		return dev_err_probe(dev, -EINVAL, "missing I2C parent\n");

	vdd = devm_regulator_get(dev, "vdd");
	if (IS_ERR(vdd))
		return dev_err_probe(dev, PTR_ERR(vdd), "cannot get module supply\n");

	adapter = of_get_i2c_adapter_by_node(bus);
	if (!adapter)
		return -EPROBE_DEFER;

	enable = gpiod_get(dev, "enable", GPIOD_OUT_LOW);
	if (IS_ERR(enable)) {
		ret = dev_err_probe(dev, PTR_ERR(enable), "cannot get module enable GPIO\n");
		goto put_adapter;
	}

	ret = regulator_enable(vdd);
	if (ret)
		goto put_gpio;
	ret = gpiod_set_value_cansleep(enable, 1);
	if (ret) {
		regulator_disable(vdd);
		goto put_gpio;
	}
	/* The module must bring up its own clock and voltage rails. */
	msleep(20);
	sensor = opi_cm5_find_sensor(adapter);
	gpiod_set_value_cansleep(enable, 0);
	/* The selected sensor driver will take ownership of the enable GPIO. */
	gpiod_put(enable);
	ret = regulator_disable(vdd);
	if (ret)
		goto put_adapter;
	if (IS_ERR(sensor)) {
		ret = dev_err_probe(dev, PTR_ERR(sensor), "cannot identify camera module\n");
		goto put_adapter;
	}

	/* The connector's endpoint is the firmware endpoint of the sensor. */
	strscpy(info.type, sensor->name);
	info.addr = sensor->address;
	info.fwnode = dev_fwnode(dev);
	client = i2c_new_client_device(adapter, &info);
	if (IS_ERR(client)) {
		ret = PTR_ERR(client);
		goto put_adapter;
	}

	ret = devm_add_action_or_reset(dev, opi_cm5_unregister_sensor, client);
	if (ret)
		goto put_adapter;

	/* The OF modalias describes the connector, so load by I2C ID. */
	if (IS_ENABLED(CONFIG_MODULES))
		request_module_nowait("i2c:%s", sensor->name);
	dev_info(dev, "detected %s\n", sensor->name);
	goto put_adapter;

put_gpio:
	gpiod_put(enable);
put_adapter:
	i2c_put_adapter(adapter);
	return ret;
}

static const struct of_device_id opi_cm5_camera_of_match[] = {
	{ .compatible = "xunlong,orangepi-cm5-rpi-camera-connector" },
	{ }
};
MODULE_DEVICE_TABLE(of, opi_cm5_camera_of_match);

static struct platform_driver opi_cm5_camera_driver = {
	.probe = opi_cm5_camera_probe,
	.driver = {
		.name = "opi-cm5-camera",
		.of_match_table = opi_cm5_camera_of_match,
	},
};
module_platform_driver(opi_cm5_camera_driver);

MODULE_DESCRIPTION("Orange Pi CM5 Raspberry Pi camera connector");
MODULE_LICENSE("GPL");
