ccflags-y += -I$(srctree)/include/linux
include $(src)/version.mak
ccflags-y += -DGMAC_KERNEL_VERSION=\"$(GMAC_KERNEL_VERSION)\"

obj-$(CONFIG_GMAC_EXTERNAL_PHY) += gmac_external_phy.o
obj-y += eth_gmac.o
eth_gmac-objs := gmac.o gmac_ethtool_ops.o gmac_phy_fixup.o gmac_pm.o gmac_proc.o gmac_netdev_ops.o autoeee/autoeee.o autoeee/phy_id_table.o

ifneq ($(CONFIG_MDIO_BSP_GEMAC), y)
eth_gmac-objs += gmac_mdio.o
endif
