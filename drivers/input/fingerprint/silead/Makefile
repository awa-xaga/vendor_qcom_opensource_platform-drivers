# SPDX-License-Identifier: GPL-2.0-only
#
# The 4.19 tree passed these through ccflags-$(CONFIG_FINGERPRINT_SILEAD),
# which is only honoured for built-in (=y) objects.  Built as a module the
# platform selection must come from ccflags-y or silead_fp.h picks the
# "common" backend and includes silead_fp_comm.h, which is not imported.
ccflags-y += -DBSP_SIL_PLAT_QCOM
ccflags-y += -DBSP_SIL_POWER_SUPPLY_REGULATOR
obj-$(CONFIG_FINGERPRINT_SILEAD)	+= silead_fp_platform.o
