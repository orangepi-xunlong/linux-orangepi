/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __SOC_ROCKCHIP_IOMMU_H
#define __SOC_ROCKCHIP_IOMMU_H

#include <linux/errno.h>
#include <linux/kconfig.h>
#include <linux/iommu.h>

struct device;

#if IS_REACHABLE(CONFIG_ROCKCHIP_IOMMU)
int rockchip_iommu_enable(struct device *dev);
int rockchip_iommu_disable(struct device *dev);
void rockchip_iommu_mask_irq(struct device *dev);
void rockchip_iommu_unmask_irq(struct device *dev);
void rockchip_iommu_set_fault_handler(struct device *dev,
				     iommu_fault_handler_t handler, void *data);
#else
static inline int rockchip_iommu_enable(struct device *dev) { return -ENODEV; }
static inline int rockchip_iommu_disable(struct device *dev) { return -ENODEV; }
static inline void rockchip_iommu_mask_irq(struct device *dev) { }
static inline void rockchip_iommu_unmask_irq(struct device *dev) { }
static inline void rockchip_iommu_set_fault_handler(struct device *dev,
						  iommu_fault_handler_t handler,
						  void *data) { }
#endif
#endif
