// SPDX-License-Identifier: GPL-2.0-only

/*
 * Copyright (c) 2012-2020, The Linux Foundation. All rights reserved.
 * Copyright (C) 2006-2007 Adam Belay <abelay@novell.com>
 * Copyright (C) 2009 Intel Corporation
 */

#define pr_fmt(fmt) "%s: " fmt, KBUILD_MODNAME

#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/suspend.h>
#include <linux/cpumask.h>
#include <linux/smp.h>
#include <linux/psci.h>
#include <linux/irqflags.h>
#include <platform/soc/qcom/lpm_levels.h>

#define NR_LPM_LEVELS 8

struct lpm_cpu_level {
	unsigned int psci_id;
	bool is_reset;
};

struct lpm_cluster_level {
	unsigned int psci_id;
	int min_child_level;
	bool notify_rpm;
	bool is_reset;
};

struct lpm_cluster {
	unsigned int psci_mode_shift;
	unsigned int psci_mode_mask;
	int nlevels;
	int default_level;
	struct lpm_cluster_level levels[NR_LPM_LEVELS];
};

struct lpm_suspend_data {
	struct lpm_cluster cluster;
	struct lpm_cpu_level cpu;
	int cpu_level_idx;
};

static struct lpm_suspend_data *lpm_data;
static struct system_pm_ops *sys_pm_ops;

uint32_t register_system_pm_ops(struct system_pm_ops *pm_ops)
{
	if (sys_pm_ops)
		return -EUSERS;

	sys_pm_ops = pm_ops;

	return 0;
}
EXPORT_SYMBOL(register_system_pm_ops);

static bool lpm_cpu_group_has_cpu(struct device_node *node, int cpu)
{
	struct device_node *target, *cpu_node;
	int idx = 0;
	bool found = false;

	target = of_get_cpu_node(cpu, NULL);
	if (!target)
		return false;

	while ((cpu_node = of_parse_phandle(node, "qcom,cpu", idx++))) {
		if (cpu_node == target)
			found = true;
		of_node_put(cpu_node);
	}

	of_node_put(target);
	return found;
}

static int lpm_parse_cpu_group(struct device_node *node,
			       struct lpm_suspend_data *d)
{
	struct device_node *child;
	int ret = -ENODEV;
	bool found = false;

	for_each_child_of_node(node, child) {
		u32 reg, psci_mode;
		int idx;

		if (!of_node_name_eq(child, "qcom,pm-cpu-level"))
			continue;

		if (of_property_read_u32(child, "reg", &reg))
			reg = 0;
		if (of_property_read_u32(child, "qcom,psci-cpu-mode",
					 &psci_mode))
			continue;

		idx = reg;
		if (!found || idx > d->cpu_level_idx) {
			d->cpu_level_idx = idx;
			d->cpu.psci_id = psci_mode;
			d->cpu.is_reset = of_property_read_bool(child,
								"qcom,is-reset");
			found = true;
		}
	}

	if (found)
		ret = 0;

	return ret;
}

static int lpm_parse_cluster(struct device_node *node,
			     struct lpm_suspend_data *d)
{
	struct lpm_cluster *c = &d->cluster;
	struct device_node *child;
	int ret;
	bool has_cpu = false;

	ret = of_property_read_u32(node, "qcom,psci-mode-shift",
				   &c->psci_mode_shift);
	if (ret)
		return ret;

	ret = of_property_read_u32(node, "qcom,psci-mode-mask",
				   &c->psci_mode_mask);
	if (ret)
		return ret;

	c->default_level = 0;

	for_each_child_of_node(node, child) {
		if (of_node_name_eq(child, "qcom,pm-cluster-level")) {
			struct lpm_cluster_level *level;

			if (c->nlevels >= NR_LPM_LEVELS)
				return -EINVAL;

			level = &c->levels[c->nlevels];

			ret = of_property_read_u32(child, "qcom,psci-mode",
						   &level->psci_id);
			if (ret)
				return ret;

			level->is_reset = of_property_read_bool(child,
								"qcom,is-reset");
			level->notify_rpm = of_property_read_bool(child,
								"qcom,notify-rpm");

			if (c->nlevels != c->default_level) {
				ret = of_property_read_u32(child,
						"qcom,min-child-idx",
						&level->min_child_level);
				if (ret)
					return ret;
			}

			c->nlevels++;
		} else if (of_node_name_eq(child, "qcom,pm-cpu")) {
			if (!lpm_cpu_group_has_cpu(child, 0))
				continue;

			ret = lpm_parse_cpu_group(child, d);
			if (ret)
				return ret;
			has_cpu = true;
		}
	}

	return has_cpu ? 0 : -ENODEV;
}

static int lpm_suspend_enter(suspend_state_t state)
{
	struct lpm_suspend_data *d = lpm_data;
	struct lpm_cluster *cluster = &d->cluster;
	struct lpm_cluster_level *level;
	struct cpumask mask;
	unsigned int state_id = 0;
	int affinity_level = 0;
	int best = cluster->default_level;
	bool cluster_selected = false;
	int i;
	bool success;

	for (i = 0; i < cluster->nlevels; i++) {
		struct lpm_cluster_level *lvl = &cluster->levels[i];

		if (d->cpu_level_idx < lvl->min_child_level)
			continue;

		if (lvl->notify_rpm) {
			if (!sys_pm_ops || !sys_pm_ops->sleep_allowed)
				continue;
			if (!sys_pm_ops->sleep_allowed())
				continue;
		}

		best = i;
	}

	level = &cluster->levels[best];
	if (level->notify_rpm) {
		cpumask_copy(&mask, cpumask_of(raw_smp_processor_id()));
		if (!sys_pm_ops || !sys_pm_ops->enter ||
		    sys_pm_ops->enter(&mask))
			best = cluster->default_level;
		else if (best != cluster->default_level)
			cluster_selected = true;
	} else if (best != cluster->default_level) {
		cluster_selected = true;
	}

	if (cluster_selected) {
		level = &cluster->levels[best];
		state_id += (level->psci_id & cluster->psci_mode_mask) <<
				cluster->psci_mode_shift;
		if (cluster->psci_mode_shift)
			affinity_level++;
		if (level->notify_rpm && sys_pm_ops &&
		    sys_pm_ops->update_wakeup)
			sys_pm_ops->update_wakeup(false);
	}

	if (d->cpu.is_reset)
		state_id += 1U << 30;
	state_id += (affinity_level & 0x3) << 24;
	state_id += d->cpu.psci_id;

	stop_critical_timings();
	success = !psci_cpu_suspend_enter(state_id);
	start_critical_timings();

	if (cluster_selected && level->notify_rpm && sys_pm_ops &&
	    sys_pm_ops->exit)
		sys_pm_ops->exit(success);

	return 0;
}

static const struct platform_suspend_ops lpm_suspend_ops = {
	.enter = lpm_suspend_enter,
	.valid = suspend_valid_only_mem,
};

static int lpm_suspend_probe(struct platform_device *pdev)
{
	struct lpm_suspend_data *d;
	struct device_node *root;
	int ret;

	d = devm_kzalloc(&pdev->dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;

	root = of_find_node_by_name(pdev->dev.of_node, "qcom,pm-cluster");
	if (!root) {
		dev_err(&pdev->dev, "Failed to find root node\n");
		return -ENODEV;
	}

	ret = lpm_parse_cluster(root, d);
	of_node_put(root);
	if (ret) {
		dev_err(&pdev->dev, "Failed to parse low power modes\n");
		return ret;
	}

	lpm_data = d;
	suspend_set_ops(&lpm_suspend_ops);

	return 0;
}

static const struct of_device_id lpm_mtch_tbl[] = {
	{ .compatible = "qcom,lpm-levels" },
	{},
};
MODULE_DEVICE_TABLE(of, lpm_mtch_tbl);

static struct platform_driver lpm_driver = {
	.probe = lpm_suspend_probe,
	.driver = {
		.name = "lpm-levels",
		.suppress_bind_attrs = true,
		.of_match_table = lpm_mtch_tbl,
	},
};
module_platform_driver(lpm_driver);

MODULE_LICENSE("GPL v2");
