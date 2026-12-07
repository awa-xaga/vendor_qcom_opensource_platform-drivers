/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * OnePlus boot-mode provider.
 *
 * The OnePlus bootloader passes the factory/self-test mode through the
 * "androidboot.ftm_mode=" kernel command line, and the recovery/charger
 * mode through "androidboot.mode=".  Consumers (fingerprint, charger,
 * external fuel gauge) use get_boot_mode() to skip normal operation in
 * factory and self-test boots.
 *
 * Imported from the SDM845 4.19 OnePlus tree
 * (drivers/oneplus/drivers/boot_mode/boot_mode.c, fd0476c96a3b) and kept
 * behaviourally identical.  The only functional change is that the
 * androidboot.mode= parser now checks the strnstr() results for NULL
 * before dereferencing them (the 4.19 code advanced a NULL pointer when
 * "androidboot.ftm_mode=" was absent, which is the normal boot path).
 */
#ifndef _ONEPLUS_BOOT_MODE_H_
#define _ONEPLUS_BOOT_MODE_H_

#include <linux/types.h>

enum oem_boot_mode {
	MSM_BOOT_MODE__NORMAL,
	MSM_BOOT_MODE__FASTBOOT,
	MSM_BOOT_MODE__RECOVERY,
	MSM_BOOT_MODE__AGING,
	MSM_BOOT_MODE__FACTORY,
	MSM_BOOT_MODE__RF,
	MSM_BOOT_MODE__WLAN,
	MSM_BOOT_MODE__MOS,
	MSM_BOOT_MODE__CHARGE,
};

enum oem_boot_mode get_boot_mode(void);

#endif /* _ONEPLUS_BOOT_MODE_H_ */
