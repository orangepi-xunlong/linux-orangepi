// SPDX-License-Identifier: GPL-2.0
/*
 * Driver for the HiSilicon SS928V100 SoC unique ID.
 *
 * The SoC mirrors the EFUSE unique ID into the SYS controller register
 * window at offset 0x1200, readable as six consecutive little-endian
 * u32 words (24 bytes in total).  The window is hard-wired read-only
 * and needs no unlock sequence.
 *
 * Two userspace interfaces are provided:
 *  - a read-only NVMEM device exposing the raw 24 bytes at
 *    /sys/bus/nvmem/devices/ss928v100-uid0/nvmem
 *  - a sysfs attribute printing the identifier as a labelled,
 *    dash-separated hex string, readable with a plain "cat":
 *    /sys/bus/platform/devices/11021200.uid/soc_uid
 */

#include <linux/io.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/nvmem-provider.h>
#include <linux/platform_device.h>
#include <linux/sysfs.h>

/* Six little-endian u32 words, as mirrored from EFUSE. */
#define SS928V100_UID_SIZE	24

/*
 * Rendered with a "serial_id: " label followed by six dash-separated hex
 * words, matchable against `xxd` on the raw NVMEM byte for byte:
 *   serial_id: 44290312-0856a123-56ce6520-0a037859-0b220600-00000000
 */
static ssize_t soc_uid_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	u8 id[SS928V100_UID_SIZE];
	void __iomem *base = dev_get_drvdata(dev);
	int i, len;

	memcpy_fromio(id, base, sizeof(id));

	len = sysfs_emit_at(buf, 0, "serial_id: ");
	for (i = 0; i < SS928V100_UID_SIZE; i += 4)
		len += sysfs_emit_at(buf, len, "%*phN%s", 4, &id[i],
				     i + 4 == SS928V100_UID_SIZE ? "\n" : "-");

	return len;
}
static DEVICE_ATTR_RO(soc_uid);

static int ss928v100_uid_read(void *context, unsigned int offset,
			      void *val, size_t bytes)
{
	memcpy_fromio(val, (void __iomem *)context + offset, bytes);

	return 0;
}

static int ss928v100_uid_probe(struct platform_device *pdev)
{
	struct nvmem_config config = {};
	struct nvmem_device *nvmem;
	void __iomem *base;
	struct resource *res;

	base = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(base))
		return PTR_ERR(base);

	platform_set_drvdata(pdev, base);

	config.dev = &pdev->dev;
	config.name = "ss928v100-uid";
	config.owner = THIS_MODULE;
	config.stride = 4;
	config.word_size = 4;
	config.size = resource_size(res);
	config.reg_read = ss928v100_uid_read;
	config.read_only = true;
	config.priv = base;

	nvmem = devm_nvmem_register(&pdev->dev, &config);
	if (IS_ERR(nvmem))
		return dev_err_probe(&pdev->dev, PTR_ERR(nvmem),
				     "failed to register nvmem device\n");

	return 0;
}

static const struct of_device_id ss928v100_uid_of_match[] = {
	{ .compatible = "vendor,ss928v100-uid" },
	{ }
};
MODULE_DEVICE_TABLE(of, ss928v100_uid_of_match);

static struct attribute *ss928v100_uid_attrs[] = {
	&dev_attr_soc_uid.attr,
	NULL,
};
ATTRIBUTE_GROUPS(ss928v100_uid);

static struct platform_driver ss928v100_uid_driver = {
	.probe = ss928v100_uid_probe,
	.driver = {
		.name = "ss928v100-uid",
		.of_match_table = ss928v100_uid_of_match,
		.dev_groups = ss928v100_uid_groups,
	},
};
module_platform_driver(ss928v100_uid_driver);

MODULE_AUTHOR("leeboby <leeboby@aliyun.com>");
MODULE_DESCRIPTION("HiSilicon SS928V100 SoC unique ID NVMEM driver");
MODULE_LICENSE("GPL");
