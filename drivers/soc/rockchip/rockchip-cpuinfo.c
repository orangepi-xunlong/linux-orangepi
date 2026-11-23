// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2017 Rockchip Electronics Co., Ltd.
 */

#include <linux/crc32.h>
#include <linux/nvmem-consumer.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>

#include <asm/cpu.h>

static int rockchip_cpuinfo_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct nvmem_cell *cell;
	u8 *id, lo[8], hi[8];
	u32 serial_lo, serial_hi;
	size_t len;
	int i;

	cell = nvmem_cell_get(dev, "id");
	if (IS_ERR(cell))
		return dev_err_probe(dev, PTR_ERR(cell), "failed to get OTP ID cell\n");

	id = nvmem_cell_read(cell, &len);
	nvmem_cell_put(cell);
	if (IS_ERR(id))
		return dev_err_probe(dev, PTR_ERR(id), "failed to read OTP ID\n");

	if (len != sizeof(lo) + sizeof(hi)) {
		kfree(id);
		return dev_err_probe(dev, -EINVAL, "invalid OTP ID length: %zu\n", len);
	}

	/* Preserve the byte order and chained CRCs used by the legacy BSP. */
	for (i = 0; i < ARRAY_SIZE(lo); i++) {
		lo[i] = id[2 * i + 1];
		hi[i] = id[2 * i];
	}
	kfree(id);

	serial_lo = crc32(0, lo, sizeof(lo));
	serial_hi = crc32(serial_lo, hi, sizeof(hi));
	cpuinfo_set_serial((u64)serial_hi << 32 | serial_lo);

	return 0;
}

static const struct of_device_id rockchip_cpuinfo_of_match[] = {
	{ .compatible = "rockchip,cpuinfo" },
	{ }
};

static struct platform_driver rockchip_cpuinfo_driver = {
	.probe = rockchip_cpuinfo_probe,
	.driver = {
		.name = "rockchip-cpuinfo",
		.of_match_table = rockchip_cpuinfo_of_match,
	},
};
builtin_platform_driver(rockchip_cpuinfo_driver);
