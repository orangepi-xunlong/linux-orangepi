/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * DisplayPort DRM helpers
 *
 * Copyright 2026 Cix Technology Group Co., Ltd.
 */

#ifndef DPTX_DRM_H
#define DPTX_DRM_H

#include <linux/device.h>

#include "dptx.h"

struct dptx_dev *dptx_bridge_alloc(struct device *dev);

#endif /* DPTX_DRM_H */
