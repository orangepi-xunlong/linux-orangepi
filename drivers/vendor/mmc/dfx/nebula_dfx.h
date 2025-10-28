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
#ifndef __NEBULA_DFX_H__
#define __NEBULA_DFX_H__

#include "nebula_dfx.h"

typedef enum {
	DEBUG_LVL_INFO = 0,
	DEBUG_LVL_NOTICE,
	DEBUG_LVL_VERBOSE,
	DEBUG_LVL_MAX,
} nebula_dfx_log_lvl;

#define MAX_STR_LEN             20
#define MAX_NAMELEN             10
#define CLOCK_KHZ               1000

enum sd_speed_class {
	SD_SPEED_CLASS0 = 0,
	SD_SPEED_CLASS1,
	SD_SPEED_CLASS2,
	SD_SPEED_CLASS3,
	SD_SPEED_CLASS4,
	SD_SPEED_CLASS_MAX,
};

enum sd_uhs_speed_grade {
	SD_SPEED_GRADE0 = 0,
	SD_SPEED_GRADE1,
	SD_SPEED_GRADE_MAX,
};
	
#endif
