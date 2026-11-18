# SPDX-License-Identifier: (GPL-2.0+ OR MIT)
rk_vcodec-objs := mpp_service.o mpp_common.o mpp_iommu.o
CFLAGS_mpp_service.o += -DMPP_VERSION='"RK3576 Linux 6.12 codec port"'
rk_vcodec-$(CONFIG_ROCKCHIP_MPP_RKVENC2) += mpp_rkvenc2.o
rk_vcodec-$(CONFIG_ROCKCHIP_MPP_JPGDEC) += mpp_jpgdec.o
rk_vcodec-$(CONFIG_ROCKCHIP_MPP_JPGENC) += mpp_jpgenc.o
obj-$(CONFIG_ROCKCHIP_MPP_SERVICE) += rk_vcodec.o

rk_vcodec-$(CONFIG_ROCKCHIP_MPP_RKVDEC2) += mpp_rkvdec2.o mpp_rkvdec2_link.o hack/mpp_hack_rk3576.o

rk_vcodec-$(CONFIG_ROCKCHIP_MPP_IEP2) += mpp_iep2.o
rk_vcodec-$(CONFIG_ROCKCHIP_MPP_VDPP) += mpp_vdpp.o
