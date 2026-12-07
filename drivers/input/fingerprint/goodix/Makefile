# SPDX-License-Identifier: GPL-2.0-only
#
# The 4.19 tree listed the three objects directly, which only links them into
# one driver when built in.  Built as a module kbuild would emit three .ko
# files, so declare one composite module (goodix_fp.ko) instead.
obj-$(CONFIG_FINGERPRINT_GOODIX)	+= goodix_fp.o
goodix_fp-y := gf_spi.o platform.o netlink.o
