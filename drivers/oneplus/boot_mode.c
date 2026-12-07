// SPDX-License-Identifier: GPL-2.0-only
/*
 * OnePlus boot-mode provider.
 *
 * Imported from the SDM845 4.19 OnePlus tree
 * (drivers/oneplus/drivers/boot_mode/boot_mode.c, fd0476c96a3b).
 * The factory/self-test mode is decoded from "androidboot.ftm_mode=" and
 * the recovery/charger mode from "androidboot.mode=" exactly as the 4.19
 * driver did with __setup()/arch_initcall().
 *
 * In this GKI vendor-module tree the driver is a module, so the 4.19
 * __setup() hook cannot see the early command line.  Instead the saved
 * command line (the same string /proc/cmdline exposes) is parsed once at
 * module load; the GKI exports it explicitly for this purpose.  The
 * get_boot_mode() result and the mode values are unchanged.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/init.h>
#include <linux/string.h>
#include <linux/oneplus/boot_mode.h>

static enum oem_boot_mode boot_mode = MSM_BOOT_MODE__NORMAL;

static const char * const enum_ftm_mode[] = {
	"normal",
	"fastboot",
	"recovery",
	"aging",
	"ftm_at",
	"ftm_rf",
	"ftm_wlan",
	"ftm_mos",
	"charge",
};

enum oem_boot_mode get_boot_mode(void)
{
	return boot_mode;
}
EXPORT_SYMBOL_GPL(get_boot_mode);

static void boot_mode_parse(const char *cmdline)
{
	const char *arg;

	if (!cmdline)
		return;

	arg = strnstr(cmdline, "androidboot.ftm_mode=", strlen(cmdline));
	if (arg) {
		arg += strlen("androidboot.ftm_mode=");
		if (strncmp(arg, "ftm_at", 6) == 0)
			boot_mode = MSM_BOOT_MODE__FACTORY;
		else if (strncmp(arg, "ftm_rf", 6) == 0)
			boot_mode = MSM_BOOT_MODE__RF;
		else if (strncmp(arg, "ftm_wlan", 8) == 0)
			boot_mode = MSM_BOOT_MODE__WLAN;
		else if (strncmp(arg, "ftm_mos", 7) == 0)
			boot_mode = MSM_BOOT_MODE__MOS;
		else if (strncmp(arg, "ftm_recovery", 12) == 0)
			boot_mode = MSM_BOOT_MODE__RECOVERY;
		else if (strncmp(arg, "ftm_aging", 9) == 0)
			boot_mode = MSM_BOOT_MODE__AGING;
		return;
	}

	arg = strnstr(cmdline, "androidboot.mode=", strlen(cmdline));
	if (arg) {
		arg += strlen("androidboot.mode=");
		if (strncmp(arg, "recovery", 8) == 0)
			boot_mode = MSM_BOOT_MODE__RECOVERY;
		else if (strncmp(arg, "charger", 7) == 0)
			boot_mode = MSM_BOOT_MODE__CHARGE;
	}
}

static int __init boot_mode_init(void)
{
	boot_mode_parse(saved_command_line);

	pr_info("kernel boot_mode = %s[%d]\n",
		enum_ftm_mode[boot_mode], boot_mode);
	return 0;
}
module_init(boot_mode_init);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus boot-mode provider");
