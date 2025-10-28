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

#define DRVNAME    "[ups-phy-proc]"
#define pr_fmt(fmt) DRVNAME ": " fmt

#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/version.h>

#include "phy.h"

#ifdef CONFIG_PROC_FS

#define  UPS_PHY_ENTRY_NAME  "ups_phy"

static void ups_phy_proc_dump(struct ups_phy_priv *priv,
	void __iomem *addr, u32 off, u32 len)
{
	int i;
	u32 val;

	if (priv->ups_phy_ops->ups_phy_read == NULL) {
		pr_err("ups_phy_read is null\n");
		return;
	}

	pr_cont("\n------------------combophy register start----------------\n\n");
	for (i = off; i < len + off; i++) {
		val = priv->ups_phy_ops->ups_phy_read(addr, i);
		if (i % 16 == 0) /* 16 bytes per line */
			pr_cont("%02x:  ", i);

		pr_cont("%02x ", val);

		if (i % 16 == 15) /* 16 bytes per line, 15 is divisor */
			pr_cont("\n");
	}
	pr_cont("\n------------------combophy register end------------------\n\n");
}

static int ups_phy_show(struct seq_file *m, void *v)
{
	struct ups_phy_priv *priv = (struct ups_phy_priv *)(m->private);
	struct ups_phy_ops *ops = priv->ups_phy_ops;

	if (ops != NULL && ops->ups_phy_dump != NULL)
		ops->ups_phy_dump(ups_phy_proc_dump, priv);

	return 0;
}

static int ups_phy_open(struct inode *inode, struct file *file)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 17, 0)
	struct ups_phy_priv *priv = pde_data(inode);
#else
	struct ups_phy_priv *priv = PDE_DATA(inode);
#endif

	return single_open(file, ups_phy_show, priv);
}

#if (LINUX_VERSION_CODE >= KERNEL_VERSION(5, 5, 0))
static const struct proc_ops g_ups_phy_proc_fops = {
	.proc_open       = ups_phy_open,
	.proc_read       = seq_read,
	.proc_lseek      = seq_lseek,
	.proc_release    = single_release,
};
#else
static const struct file_operations g_ups_phy_proc_fops = {
	.owner      = THIS_MODULE,
	.open       = ups_phy_open,
	.read       = seq_read,
	.llseek     = seq_lseek,
	.release    = single_release,
};
#endif

static struct proc_dir_entry *g_ups_phy_entry_dir = NULL;

static int ups_phy_create_proc_root_dir(void)
{
	if (g_ups_phy_entry_dir != NULL) {
		return 0;
	}

	g_ups_phy_entry_dir = proc_mkdir(UPS_PHY_ENTRY_NAME, NULL);
	if (g_ups_phy_entry_dir == NULL) {
		pr_err("Create Proc directory %s failed\n", UPS_PHY_ENTRY_NAME);
		return -1;
	}

	return 0;
}

static void ups_phy_create_proc(struct ups_phy_priv *priv)
{
	struct proc_dir_entry *entry;

	entry = proc_mkdir_data(priv->name, S_IRUSR, g_ups_phy_entry_dir, priv);
	if (entry == NULL) {
		pr_err("Create proc directory %s failed\n", priv->name);
		return;
	}

	proc_create_data("phydump", S_IRUSR | S_IRGRP, entry,
		&g_ups_phy_proc_fops, (void *)priv);
}

void ups_phy_proc_init(struct ups_phy_priv *priv)
{
	int ret;

	ret = ups_phy_create_proc_root_dir();
	if (ret < 0)
		return;

	if (strcmp(priv->name, "none") != 0) {
		ups_phy_create_proc(priv);
	}
}

void ups_phy_proc_deinit(void)
{
	if (g_ups_phy_entry_dir != NULL) {
		remove_proc_subtree(UPS_PHY_ENTRY_NAME, NULL);
		g_ups_phy_entry_dir = NULL;
	}
}

#endif /* CONFIG_PROC_FS */

