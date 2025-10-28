include $(src)/version.mak
ccflags-y += -DSDHCI_NEBULA_KERNEL_VERSION=\"$(SDHCI_NEBULA_KERNEL_VERSION)\"

ifeq ($(CONFIG_SOCT_FPGA_SUPPORT),y)
ccflags-y += -DCONFIG_NEBULA_SDHCI_FPGA_SUPPORT=y
endif

ccflags-y += -I$(src)/
ccflags-y += -I$(src)/dfx
ccflags-y += -I$(srctree)/drivers/mmc/host
ccflags-y += -I$(srctree)/drivers/mmc/core
ccflags-y += -I$(srctree)/include/huanglong/utils/
ccflags-y += -I$(srctree)/include/huanglong/
ccflags-y += -I$(srctree)/../../huanglong/linux/include/generic/
ccflags-y += -I$(srctree)/drivers/drv/ext_inc/dftevent/

mmc_src  := sdhci_nebula.o \
			adapter/nebula_adapter.o \
			adapter/nebula_quick.o \
			adapter/nebula_fmea.o \
			dfx/nebula_dfx.o \
			platform/platform_comm.o \
			dfx/mci_proc.o \
			nebula_intf.o

mod_name := sdhcinebula

mmc_plat_src-$(CONFIG_ARCH_WUDANGSTICK)  += platform/sdhci_wudangstick.o
mmc_plat_src-$(CONFIG_ARCH_SHAOLINGUN)   += platform/sdhci_wudangstick.o
mmc_plat_src-$(CONFIG_ARCH_SS928V100)    += platform/sdhci_ss928v100.o
mmc_plat_src-$(CONFIG_ARCH_SS927V100)    += platform/sdhci_ss928v100.o
mmc_plat_src-$(CONFIG_ARCH_HI3519DV500_FAMILY)  += platform/sdhci_hi3519dv500.o
mmc_plat_src-$(CONFIG_ARCH_SHAOLINSWORD) 	+= platform/sdhci_shaolinsword_c.o
mmc_plat_src-$(CONFIG_ARCH_HIWING) 		+= platform/sdhci_hiwing.o
mmc_plat_src-$(CONFIG_ARCH_EMEISWORD)    += platform/sdhci_wudangstick.o
mmc_plat_src-$(CONFIG_ARCH_SHAOLINSWORD) += sdhci_shaolinsword.o
mmc_plat_src-$(CONFIG_ARCH_SHAOLINAXE)   += platform/sdhci_shaolinaxe.o
mmc_plat_src-$(CONFIG_ARCH_SHAOLINSPEAR) += platform/sdhci_shaolinspear.o
mmc_plat_src-$(CONFIG_ARCH_SHAOLINFIST)  += platform/sdhci_shaolinfist.o
mmc_plat_src-$(CONFIG_ARCH_HI3751V811)   += platform/sdhci_hi3751v811_c.o

ifeq ($(CONFIG_SOCT_DRV_BUILD_KO),y)
CONFIG_MMC_SDHCI_SOCT := m
endif

obj-y += ${mod_name}.o

ifneq ($(CONFIG_MMC_SDHCI_SOCT)$(CONFIG_MMC_SDHCI_NEBULA),)
${mod_name}-objs := ${mmc_src} ${mmc_plat_src-y}
else
${mod_name}-objs := sdhci_shaolinsword.o adapter/nebula_fmea.o
endif

#test
