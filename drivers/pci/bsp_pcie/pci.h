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

#ifndef __ASM_MACH_PCI_H
#define __ASM_MACH_PCI_H

#include <linux/ioport.h>

struct pci_sys_data;
struct pci_ops;
struct pci_bus;
struct device;

#ifdef CONFIG_PCI_MSI
#define BSP_PCI_MSI_NR (8 * 32)
struct bsp_msi {
	DECLARE_BITMAP(used, BSP_PCI_MSI_NR);
	struct device dev;
	struct irq_domain *domain;
	struct irq_domain *msi_domain;
	unsigned long pages;
	struct mutex lock;
	int irq;
};
#endif
struct hw_pci {
#ifdef CONFIG_PCI_DOMAINS
	int domain;
#endif
#ifdef CONFIG_PCI_MSI
	struct bsp_msi msi;
#endif
	struct device *dev;
	struct pci_ops *ops;
	int nr_controllers;
	void **private_data;
	int (*setup)(int nr, struct pci_sys_data *);
	struct pci_bus *(*scan)(int nr, struct pci_sys_data *);
	void (*preinit)(void);
	void (*postinit)(void);
	u8 (*swizzle)(struct pci_dev *dev, u8 *pin);
	int (*map_irq)(const struct pci_dev *dev, u8 slot, u8 pin);
	resource_size_t (*align_resource)(struct pci_dev *dev,
					  const struct resource *res,
					  resource_size_t start,
					  resource_size_t size,
					  resource_size_t align);
	void (*add_bus)(struct pci_bus *bus);
	void (*remove_bus)(struct pci_bus *bus);
};

/*
 * Per-controller structure
 */
struct pci_sys_data {
#ifdef CONFIG_PCI_DOMAINS
	int domain;
#endif
	struct list_head node;
	int busnr; /* primary bus number			*/
	u64 mem_offset; /* bus->cpu memory mapping offset	*/
	unsigned long io_offset; /* bus->cpu IO mapping offset		*/
	struct pci_bus *bus; /* PCI bus				*/
	struct list_head resources; /* root bus resources (apertures)       */
	struct resource io_res;
	char io_res_name[12];
	/* Bridge swizzling */
	u8 (*swizzle)(struct pci_dev *, u8 *);
	/* IRQ mapping */
	int (*map_irq)(const struct pci_dev *, u8, u8);
	/* Resource alignement requirements	*/
	resource_size_t (*align_resource)(struct pci_dev *dev,
					  const struct resource *res,
					  resource_size_t start,
					  resource_size_t size,
					  resource_size_t align);
	void (*add_bus)(struct pci_bus *bus);
	void (*remove_bus)(struct pci_bus *bus);
	void *private_data; /* platform controller private data	*/
};

void __weak pcibios_update_irq(struct pci_dev *dev, int irq)
{
	dev_dbg(&dev->dev, "assigning IRQ %02d\n", irq);
	pci_write_config_byte(dev, PCI_INTERRUPT_LINE, irq);
}

int bsp_of_pci_get_host_bridge_resources(struct device *dev,
			unsigned char busno, unsigned char bus_max,
			struct list_head *resources,
			resource_size_t *io_base);

#endif /* __ASM_MACH_PCI_H */
