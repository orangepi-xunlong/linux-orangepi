// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <media/rc-map.h>

static struct rc_map_table orangepi[] = {
	{ 0x04a3, KEY_ENTER },
	{ 0x04e4, 388 },
	{ 0x04f5, KEY_BACK },
	{ 0x04bb, KEY_UP },
	{ 0x04e2, KEY_DOWN },
	{ 0x04e3, KEY_LEFT },
	{ 0x04b7, KEY_RIGHT },
	{ 0x04e0, KEY_HOME },
	{ 0x04ba, KEY_VOLUMEUP },
	{ 0x04da, KEY_VOLUMEUP },
	{ 0x04e6, KEY_VOLUMEDOWN },
	{ 0x04db, KEY_VOLUMEDOWN },
	{ 0x04bc, KEY_SEARCH },
	{ 0x04b2, KEY_POWER },
	{ 0x04e5, KEY_POWER },
	{ 0x04de, KEY_POWER },
	{ 0x04dc, KEY_MUTE },
	{ 0x04a2, KEY_MENU },
	{ 0x04ec, KEY_1 },
	{ 0x04ef, KEY_2 },
	{ 0x04ee, KEY_3 },
	{ 0x04f0, KEY_4 },
	{ 0x04f3, KEY_5 },
	{ 0x04f2, KEY_6 },
	{ 0x04f4, KEY_7 },
	{ 0x04f7, KEY_8 },
	{ 0x04f6, KEY_9 },
	{ 0x04b8, KEY_0 },
};

static struct rc_map_list orangepi_map = {
	.map = {
		.scan = orangepi,
		.size = ARRAY_SIZE(orangepi),
		.rc_proto = RC_PROTO_NEC,
		.name = "rc-orangepi",
	}
};

static int __init init_rc_map_orangepi(void)
{
	return rc_map_register(&orangepi_map);
}

static void __exit exit_rc_map_orangepi(void)
{
	rc_map_unregister(&orangepi_map);
}

module_init(init_rc_map_orangepi);
module_exit(exit_rc_map_orangepi);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Orange Pi infrared remote keymap");
