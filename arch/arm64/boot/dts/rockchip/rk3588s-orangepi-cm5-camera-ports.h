/* SPDX-License-Identifier: (GPL-2.0+ OR MIT) */

#define OPI_CM5_RPI_PORT(label, node, bus, gpio, pin) \
	label: node { \
		compatible = "xunlong,orangepi-cm5-rpi-camera-connector"; \
		i2c-parent = <&bus>; \
		vdd-supply = <&vcc_3v3_s3>; \
		enable-gpios = <&gpio pin GPIO_ACTIVE_HIGH>; \
		status = "disabled"; \
	};
