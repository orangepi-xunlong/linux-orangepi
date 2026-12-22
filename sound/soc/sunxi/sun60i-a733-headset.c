// SPDX-License-Identifier: GPL-2.0-only

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/iio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <sound/jack.h>
#include <sound/soc.h>

struct a733_headset {
	struct device *dev;
	struct iio_channel *mic;
	struct snd_soc_jack_gpio gpio;
	struct snd_soc_jack_zone mic_zone;
	struct snd_soc_jack_pin pins[2];
};

static int a733_headset_status(void *data)
{
	struct a733_headset *detector = data;
	unsigned int mic_samples = 0;
	int millivolts;
	int ret;
	int i;

	if (gpiod_get_value_cansleep(detector->gpio.desc) <= 0)
		return 0;

	for (i = 0; i < 3; i++) {
		if (i)
			usleep_range(5000, 7000);

		ret = iio_read_channel_processed(detector->mic, &millivolts);
		if (ret) {
			dev_err_ratelimited(detector->dev, "cannot read headset voltage: %d\n",
					    ret);
			continue;
		}

		if (snd_soc_jack_get_type(detector->gpio.jack, millivolts) ==
		    SND_JACK_HEADSET)
			mic_samples++;
	}

	if (gpiod_get_value_cansleep(detector->gpio.desc) <= 0)
		return 0;

	return mic_samples >= 2 ? SND_JACK_HEADSET : SND_JACK_HEADPHONE;
}

static void a733_headset_remove(struct snd_soc_component *component)
{
	struct a733_headset *detector = snd_soc_component_get_drvdata(component);

	if (detector->gpio.desc) {
		snd_soc_jack_free_gpios(detector->gpio.jack, 1, &detector->gpio);
		detector->gpio.desc = NULL;
	}
}

static int a733_headset_set_jack(struct snd_soc_component *component,
				 struct snd_soc_jack *jack, void *data)
{
	struct a733_headset *detector = snd_soc_component_get_drvdata(component);
	int ret;

	if (!jack) {
		a733_headset_remove(component);
		return 0;
	}

	if (detector->gpio.desc)
		return -EBUSY;

	detector->gpio.desc = gpiod_get(detector->dev, "detect", GPIOD_IN);
	if (IS_ERR(detector->gpio.desc)) {
		ret = PTR_ERR(detector->gpio.desc);
		detector->gpio.desc = NULL;
		return dev_err_probe(detector->dev, ret, "cannot request jack detect GPIO\n");
	}

	ret = snd_soc_jack_add_pins(jack, ARRAY_SIZE(detector->pins),
				    detector->pins);
	if (ret)
		goto put_gpio;

	ret = snd_soc_jack_add_zones(jack, 1, &detector->mic_zone);
	if (ret)
		goto put_gpio;

	ret = snd_soc_jack_add_gpios(jack, 1, &detector->gpio);
	if (!ret)
		return 0;

put_gpio:
	gpiod_put(detector->gpio.desc);
	detector->gpio.desc = NULL;
	return dev_err_probe(detector->dev, ret, "cannot initialize headset detection\n");
}

static int a733_headset_get_jack_type(struct snd_soc_component *component)
{
	return SND_JACK_HEADSET;
}

static const struct snd_soc_component_driver a733_headset_component = {
	.name = "sun60i-a733-headset",
	.set_jack = a733_headset_set_jack,
	.get_jack_type = a733_headset_get_jack_type,
	.remove = a733_headset_remove,
};

static int a733_headset_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct a733_headset *detector;

	detector = devm_kzalloc(dev, sizeof(*detector), GFP_KERNEL);
	if (!detector)
		return -ENOMEM;

	detector->dev = dev;
	detector->mic = devm_iio_channel_get(dev, "mic");
	if (IS_ERR(detector->mic))
		return dev_err_probe(dev, PTR_ERR(detector->mic),
				     "cannot get headset voltage channel\n");

	/* The open contact measures about 1.64 V and a grounded contact near 0 V. */
	detector->mic_zone.min_mv = 100;
	detector->mic_zone.max_mv = 1500;
	detector->mic_zone.jack_type = SND_JACK_HEADSET;

	detector->pins[0].pin = "Headphones";
	detector->pins[0].mask = SND_JACK_HEADPHONE;
	detector->pins[1].pin = "Headset Mic";
	detector->pins[1].mask = SND_JACK_MICROPHONE;

	detector->gpio.name = "Headset detection";
	detector->gpio.report = SND_JACK_HEADSET;
	detector->gpio.debounce_time = 200;
	detector->gpio.jack_status_check = a733_headset_status;
	detector->gpio.data = detector;

	platform_set_drvdata(pdev, detector);

	return devm_snd_soc_register_component(dev, &a733_headset_component,
					       NULL, 0);
}

static const struct of_device_id a733_headset_of_match[] = {
	{ .compatible = "xunlong,orangepi-4-pro-headset" },
	{ }
};
MODULE_DEVICE_TABLE(of, a733_headset_of_match);

static struct platform_driver a733_headset_driver = {
	.probe = a733_headset_probe,
	.driver = {
		.name = "sun60i-a733-headset",
		.of_match_table = a733_headset_of_match,
	},
};
module_platform_driver(a733_headset_driver);

MODULE_DESCRIPTION("Orange Pi 4 Pro ADC headset jack detector");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("IIO_CONSUMER");
