// SPDX-License-Identifier: GPL-2.0-only
/*
 * Compatibility sysfs attributes for userspace which expects the legacy
 * ADSP loader interface while remoteproc owns firmware loading.
 */

#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/kobject.h>
#include <linux/module.h>
#include <linux/sysfs.h>

static ssize_t boot_show(struct kobject *kobj, struct kobj_attribute *attr,
			 char *buf)
{
	return sysfs_emit(buf, "1\n");
}

static ssize_t boot_store(struct kobject *kobj, struct kobj_attribute *attr,
			  const char *buf, size_t count)
{
	return count;
}

static ssize_t ssr_show(struct kobject *kobj, struct kobj_attribute *attr,
			char *buf)
{
	return sysfs_emit(buf, "0\n");
}

static ssize_t ssr_store(struct kobject *kobj, struct kobj_attribute *attr,
			 const char *buf, size_t count)
{
	return count;
}

static struct kobj_attribute boot_attribute =
	__ATTR(boot, 0644, boot_show, boot_store);
static struct kobj_attribute ssr_attribute =
	__ATTR(ssr, 0644, ssr_show, ssr_store);

static struct attribute *adsp_loader_attrs[] = {
	&boot_attribute.attr,
	&ssr_attribute.attr,
	NULL,
};

static const struct attribute_group adsp_loader_group = {
	.attrs = adsp_loader_attrs,
};

static struct kobject *boot_adsp_obj;

static int __init adsp_loader_init(void)
{
	int ret;

	boot_adsp_obj = kobject_create_and_add("boot_adsp", kernel_kobj);
	if (!boot_adsp_obj)
		return -ENOMEM;

	ret = sysfs_create_group(boot_adsp_obj, &adsp_loader_group);
	if (ret) {
		kobject_put(boot_adsp_obj);
		boot_adsp_obj = NULL;
	}

	return ret;
}

static void __exit adsp_loader_exit(void)
{
	if (boot_adsp_obj)
		kobject_put(boot_adsp_obj);
}

module_init(adsp_loader_init);
module_exit(adsp_loader_exit);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Legacy ADSP loader sysfs compatibility");
