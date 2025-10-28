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

#ifndef GMAC_PROC_H
#define GMAC_PROC_H

#include <linux/sockios.h>

#define SIOCSETPM	(SIOCDEVPRIVATE + 4) /* set pmt wake up config */
#define SIOCSETSUSPEND	(SIOCDEVPRIVATE + 5) /* call dev->suspend, debug */
#define SIOCSETRESUME	(SIOCDEVPRIVATE + 6) /* call dev->resume, debug */
#define SIOCGETPM	(SIOCDEVPRIVATE + 7) /* get pmt wake up config */

void gmac_proc_create(void);
void gmac_proc_destroy(void);

/* netdev ops related func */
int set_suspend(int eth_n);
int set_resume(int eth_n);

#endif
