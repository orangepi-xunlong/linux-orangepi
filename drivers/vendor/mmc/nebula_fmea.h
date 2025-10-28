/*
 * Copyright (c) 2025 HiSilicon (Shanghai) Technologies Co., Ltd.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 * 
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * 
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see
 * <https://www.gnu.org/licenses/>.
 */

#ifndef __SDHCI_FMEA_H__
#define __SDHCI_FMEA_H__

#include "sdhci.h"

#include "nebula_fmea.h"

#define SDHCI_FMEA_LIFE_TIME_EXCEED 955465100

#define DEVICE_LIFE_CHECK_INTERVAL (3600)
#define DEVICE_LIFE_TIME_EST_VAL (0x5)

typedef struct sdhci_nebula_fmea {
	struct sdhci_host *host;
	struct delayed_work mmc_lifecheck_work;
	int life_check_interval;
} nebula_fmea;

int sdhci_nebula_fmea_init(struct sdhci_host *host, nebula_fmea *fmea);
int sdhci_nebula_fmea_deinit(nebula_fmea *fmea);
#endif
