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

#include <linux/proc_fs.h>

#include <linux/version.h>
#include "gmac_pm.h"
#include "gmac_proc.h"

/* debug code */
int set_suspend(int eth_n)
{
	return 0;
}

/* debug code */
int set_resume(int eth_n)
{
	return 0;
}

static int hw_states_read(struct seq_file *m, void *v)
{
	return 0;
}

static struct proc_dir_entry *gmac_proc_root;

static int proc_open_hw_states_read(struct inode *inode, struct file *file)
{
	return single_open(file, hw_states_read, pde_data(inode));
}

static int gmac_proc_version_show(struct seq_file *m, void *v)
{
	seq_printf(m, "version: %s\n", GMAC_KERNEL_VERSION);
	return 0;
}

static int gmac_proc_version_open(struct inode *inode, struct file *file)
{
	return single_open(file, gmac_proc_version_show, pde_data(inode));
}
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 10, 0)
static struct proc_file {
	char *name;
	const struct proc_ops ops;

} proc_file[] = {
	{
		.name = "hw_stats",
		.ops = {
			.proc_open           = proc_open_hw_states_read,
			.proc_read           = seq_read,
			.proc_lseek          = seq_lseek,
			.proc_release        = single_release,
		},
	},
	{
		.name = "version",
		.ops = {
			.proc_open           = gmac_proc_version_open,
			.proc_read           = seq_read,
			.proc_lseek          = seq_lseek,
			.proc_release        = single_release,
		},
	}
};
#else
static struct proc_file {
	char *name;
	const struct file_operations ops;

} proc_file[] = {
	{
		.name = "hw_stats",
		.ops = {
			.open           = proc_open_hw_states_read,
			.read           = seq_read,
			.llseek         = seq_lseek,
			.release        = single_release,
		},
	},
	{
		.name = "version",
		.ops = {
			.open           = gmac_proc_version_open,
			.read           = seq_read,
			.llseek         = seq_lseek,
			.release        = single_release,
		},
	}
};
#endif
/*
 * /proc/gmac/
 *	|---hw_stats
 *	|---skb_pools
 */
void gmac_proc_create(void)
{
	struct proc_dir_entry *entry = NULL;
	int i;

	gmac_proc_root = proc_mkdir("gmac", NULL);
	if (gmac_proc_root == NULL)
		return;

	for (i = 0; i < ARRAY_SIZE(proc_file); i++) {
		entry = proc_create(proc_file[i].name, 0, gmac_proc_root, &proc_file[i].ops);
		if (entry == NULL)
			pr_err("failed to create %s\n", proc_file[i].name);
	}
}

void gmac_proc_destroy(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(proc_file); i++)
		remove_proc_entry(proc_file[i].name, gmac_proc_root);

	remove_proc_entry("gmac", NULL);
}
