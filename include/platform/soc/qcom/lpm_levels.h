/* SPDX-License-Identifier: GPL-2.0-only */

/*
 * Copyright (c) 2018-2019, The Linux Foundation. All rights reserved.
 */

#ifndef __SOC_QCOM_LPM_LEVEL_H__
#define __SOC_QCOM_LPM_LEVEL_H__

#include <linux/cpumask.h>
#include <linux/types.h>

struct system_pm_ops {
	int (*enter)(struct cpumask *mask);
	void (*exit)(bool success);
	int (*update_wakeup)(bool b);
	bool (*sleep_allowed)(void);
};

uint32_t register_system_pm_ops(struct system_pm_ops *pm_ops);

#endif
