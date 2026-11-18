# SPDX-License-Identifier: GPL-2.0
obj-$(CONFIG_VIDEO_ROCKCHIP_ISP) += video_rkisp.o

video_rkisp-objs += hw.o \
		dev.o \
		rkisp.o \
		regs.o \
		common.o \
		isp_stats.o \
		isp_params.o \
		capture.o \
		dmarx.o \
		csi.o \
		procfs.o

video_rkisp-$(CONFIG_VIDEO_ROCKCHIP_ISP_VERSION_V39) += \
		capture_v39.o \
		isp_params_v39.o \
		isp_stats_v39.o \
		isp_pdaf.o \
		isp_sditf.o
