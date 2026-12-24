/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * DisplayPort transmitter bridge driver
 *
 * Copyright (C) 2026 Trilinear Technologies
 * Copyright 2026 Cix Technology Group Co., Ltd.
 */

#ifndef DRM_BRIDGE_TRILINEAR_DP_H
#define DRM_BRIDGE_TRILINEAR_DP_H

#include <linux/types.h>

#include <drm/display/drm_dp.h>

struct device;
struct dptx_dev;

/**
 * struct dptx_plat_data - platform glue for the DPTX bridge
 * @adapter_config: programs the SoC side pixel format and pixel-per-clock
 *                  mode for a stream; @stream_id is the SST stream index,
 *                  @format the pixel format carried on the link and @ppc2
 *                  whether the stream runs at two pixels per clock
 * @host_config: initializes SoC-specific clock and pad registers after reset
 * @aux_set_tx: switches an external AUX transceiver between TX and RX
 * @aux_clock_mhz: AUX reference clock in MHz when independent of APB
 * @audio: transmitter supports I2S audio packets over DisplayPort
 * @phy_ready_in_configure: PHY readiness is checked by phy_configure()
 *                         instead of the transmitter's PHY status register
 * @num_stream_clks: number of stream clocks, with zero using the core default
 * @oob_hpd: HPD is reported out of band, for example through a USB-C port
 *           controller, instead of being wired to the transmitter
 * @max_bw_code: highest DP link bandwidth code (DP_LINK_BW_*) the platform's
 *               DP output supports
 *
 * The bridge driver owns the DP protocol and the DRM bridge; the platform
 * integration fills in the parts that are wired differently between SoCs.
 */
struct dptx_plat_data {
	void (*adapter_config)(void *priv, unsigned int stream_id,
			       enum dp_pixelformat format, bool ppc2);
	void (*host_config)(void *priv);
	int (*aux_set_tx)(void *priv, bool tx);
	u16 aux_clock_mhz;
	bool oob_hpd;
	bool audio;
	bool phy_ready_in_configure;
	u8 num_stream_clks;
	u8 max_bw_code;
};

/**
 * trilinear_dptx_probe - allocate and register a DPTX bridge
 * @dev: device backing the transmitter
 * @soc_data: platform glue for this transmitter
 * @priv: opaque context passed back to &dptx_plat_data.adapter_config
 *
 * Return: the DPTX device on success, or an ERR_PTR() on failure.
 */
struct dptx_dev *trilinear_dptx_probe(struct device *dev,
				      const struct dptx_plat_data *soc_data,
				      void *priv);

/**
 * trilinear_dptx_suspend - prepare a DPTX bridge for system sleep
 * @dp: DPTX device returned by trilinear_dptx_probe()
 *
 * Return: 0 on success, or a negative error code.
 */
int trilinear_dptx_suspend(struct dptx_dev *dp);

/**
 * trilinear_dptx_resume - restore a DPTX bridge after system sleep
 * @dp: DPTX device returned by trilinear_dptx_probe()
 *
 * Return: 0 on success, or a negative error code.
 */
int trilinear_dptx_resume(struct dptx_dev *dp);

/**
 * trilinear_dptx_remove - tear down a DPTX bridge on driver removal
 * @dp: DPTX device returned by trilinear_dptx_probe()
 *
 * Called from the platform remove callback, before the device is deleted.
 * The device link to the display controller is dropped here, since device
 * links are purged on removal and cannot be released afterwards.
 */
void trilinear_dptx_remove(struct dptx_dev *dp);

/**
 * trilinear_dptx_shutdown - stop a DPTX bridge on system shutdown
 * @dp: DPTX device returned by trilinear_dptx_probe()
 */
void trilinear_dptx_shutdown(struct dptx_dev *dp);

#endif /* DRM_BRIDGE_TRILINEAR_DP_H */
