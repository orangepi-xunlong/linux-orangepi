// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <media/rc-map.h>

static struct rc_map_table orangepi[] = {
	/* The legacy Rockchip key table uses the inverted NEC command byte. */
	{ 0x045c, KEY_ENTER },
	{ 0x041b, 388 },
	{ 0x040a, KEY_BACK },
	{ 0x0444, KEY_UP },
	{ 0x041d, KEY_DOWN },
	{ 0x041c, KEY_LEFT },
	{ 0x0448, KEY_RIGHT },
	{ 0x041f, KEY_HOME },
	{ 0x0445, KEY_VOLUMEUP },
	{ 0x0425, KEY_VOLUMEUP },
	{ 0x0419, KEY_VOLUMEDOWN },
	{ 0x0424, KEY_VOLUMEDOWN },
	{ 0x0443, KEY_SEARCH },
	{ 0x044d, KEY_POWER },
	{ 0x041a, KEY_POWER },
	{ 0x0421, KEY_POWER },
	{ 0x0423, KEY_MUTE },
	{ 0x045d, KEY_MENU },
	{ 0x0413, KEY_1 },
	{ 0x0410, KEY_2 },
	{ 0x0411, KEY_3 },
	{ 0x040f, KEY_4 },
	{ 0x040c, KEY_5 },
	{ 0x040d, KEY_6 },
	{ 0x040b, KEY_7 },
	{ 0x0408, KEY_8 },
	{ 0x0409, KEY_9 },
	{ 0x0447, KEY_0 },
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
