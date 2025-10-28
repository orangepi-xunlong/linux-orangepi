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
#ifndef __VENDOR_I2C_DEV_H
#define __VENDOR_I2C_DEV_H

#include <linux/i2c.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#define I2C_CONFIG_MUL_REG	0x070c
#define I2C_CONFIG_FLAGS	0x070d

int i2c_config_flags(struct i2c_client *client, unsigned long arg);

int i2c_config_mul_reg(struct i2c_client *client, unsigned long arg);

#endif /* __VENDOR_I2C_DEV_H */
