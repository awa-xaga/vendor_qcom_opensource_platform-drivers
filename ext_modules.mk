# SPDX-License-Identifier: GPL-2.0-only
#
# EXT_MODULES_MAKEFILE for kernel_platform/build/kernel/build.sh on SDM845.
# Builds platform-drivers first, then all QTI vendor modules against the
# generated platform_autoconf.h and Module.symvers without modifying vendor trees.

KERNEL_SRC ?= $(CURDIR)/common
ROOT_DIR   ?= $(abspath $(KERNEL_SRC)/..)
O          ?= $(ROOT_DIR)/out
JOBS       ?= $(shell nproc)
SDM845_GPU ?= native

VENDOR_ROOT := $(ROOT_DIR)/vendor/qcom/opensource
PLAT_SRC    := $(VENDOR_ROOT)/platform-drivers
WALT_SRC    := $(VENDOR_ROOT)/sched-walt
AUDIO_SRC   := $(VENDOR_ROOT)/audio-kernel-legacy
STAGE_ROOT  := $(O)/ext-stage
PLAT_OUT    := $(STAGE_ROOT)/platform-drivers
WALT_OUT    := $(STAGE_ROOT)/sched-walt
AUDIO_OUT   := $(STAGE_ROOT)/audio-kernel-legacy
PLAT_SYMVERS := $(PLAT_OUT)/Module.symvers
PLAT_AUTOCONF := $(PLAT_OUT)/platform_autoconf.h

COMMON_MAKE_FLAGS := \
	-C $(KERNEL_SRC) \
	O=$(O) \
	ARCH=$(ARCH) \
	LLVM=$(LLVM) \
	LLVM_IAS=$(LLVM_IAS) \
	-j$(JOBS)

INSTALL_FLAGS := \
	INSTALL_MOD_PATH=$(INSTALL_MOD_PATH) \
	INSTALL_HDR_PATH=$(INSTALL_HDR_PATH) \
	$(if $(INSTALL_MOD_STRIP),INSTALL_MOD_STRIP=$(INSTALL_MOD_STRIP))

VENDOR_KCFLAGS := \
	-D__ANDROID_COMMON_KERNEL__ \
	-I$(PLAT_SRC)/include \
	-I$(PLAT_SRC)/include/uapi \
	-I$(WALT_SRC)/include \
	-include $(PLAT_AUTOCONF)

VENDOR_BASE_ARGS := \
	CONFIG_ARCH_SDM845=y \
	KERNEL_SRC=$(KERNEL_SRC) \
	KERNEL_ROOT=$(PLAT_SRC) \
	KCFLAGS="$(VENDOR_KCFLAGS)"

.PHONY: all platform walt audio_legacy display camera securemsm gpu video wlan_platform qcacld

all: platform walt audio_legacy display camera securemsm gpu video wlan_platform qcacld

platform:
	@rm -rf $(PLAT_OUT) && mkdir -p $(STAGE_ROOT)
	@cp -a $(PLAT_SRC) $(PLAT_OUT)
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(PLAT_OUT) KCFLAGS="-D__ANDROID_COMMON_KERNEL__ -I$(WALT_SRC)/include" modules
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(PLAT_OUT) $(INSTALL_FLAGS) INSTALL_MOD_DIR=extra/platform-drivers modules_install

audio_legacy: platform
	@rm -rf $(AUDIO_OUT) && mkdir -p $(STAGE_ROOT)
	@cp -a $(AUDIO_SRC) $(AUDIO_OUT)
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(AUDIO_OUT) \
		CONFIG_ARCH_SDM845=y \
		KERNEL_SRC=$(KERNEL_SRC) \
		KERNEL_ROOT=$(PLAT_SRC) \
		PLATFORM_DRIVERS_ROOT=$(PLAT_OUT) \
		KBUILD_EXTRA_SYMBOLS="$(PLAT_SYMVERS)" \
		modules
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(AUDIO_OUT) $(INSTALL_FLAGS) \
		INSTALL_MOD_DIR=extra/audio-kernel-legacy modules_install

walt: platform
	@rm -rf $(WALT_OUT) && mkdir -p $(STAGE_ROOT)
	@cp -a $(WALT_SRC) $(WALT_OUT)
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(WALT_OUT) \
		$(VENDOR_BASE_ARGS) \
		KBUILD_EXTRA_SYMBOLS="$(PLAT_SYMVERS)" \
		modules
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(WALT_OUT) $(INSTALL_FLAGS) \
		INSTALL_MOD_DIR=extra/sched-walt modules_install

display: platform
	@rm -rf $(STAGE_ROOT)/display-drivers && mkdir -p $(STAGE_ROOT)
	@cp -a $(VENDOR_ROOT)/display-drivers $(STAGE_ROOT)/display-drivers
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/display-drivers \
		$(VENDOR_BASE_ARGS) \
		CONFIG_DRM_MSM=m \
		DISPLAY_ROOT=$(STAGE_ROOT)/display-drivers \
		MODNAME=msm_drm \
		BOARD_PLATFORM=sdm845 \
		KBUILD_EXTRA_SYMBOLS="$(PLAT_SYMVERS)" \
		modules
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/display-drivers $(INSTALL_FLAGS) \
		INSTALL_MOD_DIR=extra/display-drivers modules_install

camera: platform
	@rm -rf $(STAGE_ROOT)/camera-kernel-legacy && mkdir -p $(STAGE_ROOT)
	@cp -a $(VENDOR_ROOT)/camera-kernel-legacy $(STAGE_ROOT)/camera-kernel-legacy
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/camera-kernel-legacy \
		$(VENDOR_BASE_ARGS) \
		KCFLAGS="$(VENDOR_KCFLAGS) -I$(KERNEL_SRC)" \
		CAMERA_KERNEL_ROOT=$(STAGE_ROOT)/camera-kernel-legacy \
		MODNAME=camera \
		BOARD_PLATFORM=sdm845 \
		KBUILD_EXTRA_SYMBOLS="$(PLAT_SYMVERS)" \
		modules
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/camera-kernel-legacy $(INSTALL_FLAGS) \
		INSTALL_MOD_DIR=extra/camera-kernel-legacy modules_install

securemsm: platform
	@rm -rf $(STAGE_ROOT)/securemsm-kernel && mkdir -p $(STAGE_ROOT)
	@cp -a $(VENDOR_ROOT)/securemsm-kernel $(STAGE_ROOT)/securemsm-kernel
	@cp -f $(PLAT_SRC)/Kbuild.securemsm-sdm845 $(STAGE_ROOT)/securemsm-kernel/Kbuild
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/securemsm-kernel \
		$(VENDOR_BASE_ARGS) \
		CONFIG_QSEECOM=m \
		SSG_MODULE_ROOT=$(STAGE_ROOT)/securemsm-kernel \
		KBUILD_EXTRA_SYMBOLS="$(PLAT_SYMVERS)" \
		modules
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/securemsm-kernel $(INSTALL_FLAGS) \
		INSTALL_MOD_DIR=extra/securemsm-kernel modules_install

gpu: platform
ifeq ($(SDM845_GPU),native)
	@rm -rf $(STAGE_ROOT)/graphics-kernel && mkdir -p $(STAGE_ROOT)
	@cp -a $(VENDOR_ROOT)/graphics-kernel $(STAGE_ROOT)/graphics-kernel
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/graphics-kernel \
		$(VENDOR_BASE_ARGS) \
		CONFIG_QCOM_KGSL=m \
		KGSL_PATH=$(STAGE_ROOT)/graphics-kernel \
		MODNAME=msm_kgsl \
		BOARD_PLATFORM=sdm845 \
		CONFIG_ARM_SMMU=m \
		KBUILD_EXTRA_SYMBOLS="$(PLAT_SYMVERS)" \
		modules
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/graphics-kernel $(INSTALL_FLAGS) \
		INSTALL_MOD_DIR=extra/graphics-kernel modules_install
else
	@rm -rf $(STAGE_ROOT)/graphics-kernel-legacy && mkdir -p $(STAGE_ROOT)
	@cp -a $(VENDOR_ROOT)/graphics-kernel-legacy $(STAGE_ROOT)/graphics-kernel-legacy
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/graphics-kernel-legacy \
		$(VENDOR_BASE_ARGS) \
		CONFIG_QCOM_KGSL_IOMMU=y \
		KBUILD_EXTRA_SYMBOLS="$(PLAT_SYMVERS)" \
		modules
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/graphics-kernel-legacy $(INSTALL_FLAGS) \
		INSTALL_MOD_DIR=extra/graphics-kernel-legacy modules_install
endif

video: platform
	@rm -rf $(STAGE_ROOT)/video-drivers-legacy && mkdir -p $(STAGE_ROOT)
	@cp -a $(VENDOR_ROOT)/video-drivers-legacy $(STAGE_ROOT)/video-drivers-legacy
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/video-drivers-legacy \
		$(VENDOR_BASE_ARGS) \
		KBUILD_EXTRA_SYMBOLS="$(PLAT_SYMVERS)" \
		modules
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/video-drivers-legacy $(INSTALL_FLAGS) \
		INSTALL_MOD_DIR=extra/video-drivers-legacy modules_install

wlan_platform: platform
	@rm -rf $(STAGE_ROOT)/wlan-platform && mkdir -p $(STAGE_ROOT)
	@cp -a $(VENDOR_ROOT)/wlan/platform $(STAGE_ROOT)/wlan-platform
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/wlan-platform \
		$(VENDOR_BASE_ARGS) \
		WLAN_PLATFORM_ROOT=$(STAGE_ROOT)/wlan-platform \
		WLAN_PLATFORM_API_ROOT=$(PLAT_SRC) \
		CONFIG_ICNSS2=m \
		CONFIG_CNSS_UTILS=m \
		CONFIG_CNSS_OUT_OF_TREE=y \
		CONFIG_CNSS_QMI_SVC=m \
		CONFIG_CNSS_PLAT_IPC_QMI_SVC=m \
		CONFIG_ICNSS2_QMI=y \
		CONFIG_CNSS_GENL=m \
		CONFIG_WCNSS_MEM_PRE_ALLOC=m \
		KBUILD_EXTRA_SYMBOLS="$(PLAT_SYMVERS)" \
		modules
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/wlan-platform $(INSTALL_FLAGS) \
		INSTALL_MOD_DIR=extra/wlan-platform modules_install

qcacld: platform wlan_platform
	@rm -rf $(STAGE_ROOT)/qcacld-3.0 $(STAGE_ROOT)/qca-wifi-host-cmn && mkdir -p $(STAGE_ROOT)
	@cp -a $(VENDOR_ROOT)/wlan/qcacld-3.0 $(STAGE_ROOT)/qcacld-3.0
	@cp -a $(VENDOR_ROOT)/wlan/qca-wifi-host-cmn $(STAGE_ROOT)/qca-wifi-host-cmn
	@rm -f $(STAGE_ROOT)/qcacld-3.0/cmn && ln -s ../qca-wifi-host-cmn $(STAGE_ROOT)/qcacld-3.0/cmn
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/qcacld-3.0 \
		$(VENDOR_BASE_ARGS) \
		WLAN_ROOT=$(STAGE_ROOT)/qcacld-3.0 \
		WLAN_COMMON_ROOT=cmn \
		WLAN_FW_API=$(VENDOR_ROOT)/wlan/fw-api \
		WLAN_PLATFORM_ROOT=$(VENDOR_ROOT)/wlan/platform \
		WLAN_PLATFORM_INC=$(VENDOR_ROOT)/wlan/platform/inc \
		WLAN_CFG80211_ROOT=$(PLAT_SRC) \
		WLAN_PROFILE=fajita \
		MODNAME=wlan \
		DEVNAME=wlan \
		WLAN_CTRL_NAME=wlan \
		CONFIG_QCA_CLD_WLAN=m \
		CONFIG_QCA_WIFI_2_0=1 \
		CONFIG_QCA_WIFI_ISOC=0 \
		CONFIG_ICNSS2=m \
		CONFIG_CNSS_UTILS=m \
		CONFIG_CNSS_OUT_OF_TREE=y \
		KBUILD_EXTRA_SYMBOLS="$(PLAT_SYMVERS) $(STAGE_ROOT)/wlan-platform/Module.symvers" \
		modules
	$(MAKE) $(COMMON_MAKE_FLAGS) M=$(STAGE_ROOT)/qcacld-3.0 $(INSTALL_FLAGS) \
		INSTALL_MOD_DIR=extra/qcacld-3.0 modules_install
