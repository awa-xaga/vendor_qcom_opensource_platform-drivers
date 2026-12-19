# SPDX-License-Identifier: GPL-2.0-only
platform_root := $(src)
PLATFORM_CONFIG ?= arch/arm64/configs/vendor/sdm845_GKI.config
platform_config_file := $(platform_root)/$(PLATFORM_CONFIG)
include $(platform_config_file)

platform_autoconf := $(obj)/platform_autoconf.h
$(shell awk 'BEGIN { \
		print "/* Auto-generated from $(PLATFORM_CONFIG) - do not edit */"; \
		print "#ifndef _PLATFORM_AUTOCONF_H"; \
		print "#define _PLATFORM_AUTOCONF_H"; \
	} \
	/^[[:space:]]*#/ || /^[[:space:]]*$$/ { next } \
	/^CONFIG_[A-Za-z0-9_]+=/ { \
		eq = index($$0, "="); \
		key = substr($$0, 1, eq - 1); \
		val = substr($$0, eq + 1); \
		if (val == "y") print "#define " key " 1"; \
		else if (val == "m") print "#define " key "_MODULE 1"; \
		else if (val != "n") print "#define " key " " val; \
	} \
	END { print "#endif"; }' "$(platform_config_file)" > "$(platform_autoconf).tmp" && \
	(cmp -s "$(platform_autoconf).tmp" "$(platform_autoconf)" || mv "$(platform_autoconf).tmp" "$(platform_autoconf)") && \
	rm -f "$(platform_autoconf).tmp")

subdir-ccflags-y += -I$(platform_root)/include -I$(platform_root)/include/uapi
subdir-ccflags-y += -include $(platform_autoconf)
obj-m += drivers/base/regmap/
obj-m += drivers/bluetooth/
obj-m += drivers/char/
obj-m += drivers/clk/qcom/
obj-m += drivers/cpufreq/
obj-m += drivers/cpuidle/governors/
obj-m += drivers/crypto/
obj-m += drivers/crypto/qce/
obj-m += drivers/dma-buf/
obj-m += drivers/dma-buf/heaps/
obj-m += drivers/dma/qcom/
obj-m += drivers/extcon/
obj-m += drivers/firmware/
obj-m += drivers/hwspinlock/
obj-m += drivers/i2c/busses/
obj-m += drivers/iio/adc/
obj-m += drivers/input/fingerprint/fingerprint_detect/
obj-m += drivers/input/fingerprint/fpc/
obj-m += drivers/input/fingerprint/goodix/
obj-m += drivers/input/fingerprint/silead/
obj-m += drivers/input/misc/
obj-m += drivers/input/rmi4/
obj-m += drivers/interconnect/qcom/
obj-m += drivers/iommu/
obj-m += drivers/iommu/arm/arm-smmu/
obj-m += drivers/irqchip/
obj-m += drivers/leds/
obj-m += drivers/mailbox/
obj-m += drivers/media/platform/qcom/camss/
obj-m += drivers/media/platform/qcom/venus/
obj-m += drivers/media/v4l2-core/
obj-m += drivers/mfd/
obj-m += drivers/mmc/host/
obj-m += drivers/net/ipa/
obj-m += drivers/nfc/
obj-m += drivers/nvmem/
obj-m += drivers/oneplus/
obj-m += drivers/phy/qualcomm/
obj-m += drivers/pinctrl/qcom/
obj-m += drivers/platform/msm/
obj-m += drivers/power/reset/
obj-m += drivers/power/supply/qcom/
obj-m += drivers/pwm/
obj-m += drivers/regulator/
obj-m += drivers/remoteproc/
obj-m += drivers/reset/
obj-m += drivers/rpmsg/
obj-m += drivers/rtc/
obj-m += drivers/scsi/ufs/
obj-m += drivers/slimbus/
obj-m += drivers/soc/qcom/
obj-m += drivers/soc/qcom/mem_buf/
obj-m += drivers/soundwire/
obj-m += drivers/spi/
obj-m += drivers/spmi/
obj-m += drivers/thermal/qcom/
obj-m += drivers/tty/serial/
obj-m += drivers/uio/msm_sharedmem/
obj-m += drivers/usb/dwc3/
obj-m += drivers/usb/pd/
obj-m += drivers/usb/phy/
obj-m += drivers/video/backlight/
obj-m += drivers/watchdog/
obj-m += net/qrtr/
obj-m += net/wireless/
obj-m += sound/soc/codecs/
obj-m += sound/soc/qcom/
obj-m += sound/soc/qcom/qdsp6/
