/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2023, Qualcomm Innovation Center, Inc. All rights reserved.
 */

#ifndef __DRIVERS_CLK_QCOM_VDD_LEVEL_SDM845_H
#define __DRIVERS_CLK_QCOM_VDD_LEVEL_SDM845_H

#include <linux/regulator/consumer.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <dt-bindings/regulator/qcom,rpmh-regulator-levels.h>

#include "vdd-class.h"

static inline void sdm845_detach_vdd_domain(void *data)
{
	struct clk_vdd_class *vdd = data;

	if (vdd->cur_level > 0 && vdd->cur_level < vdd->num_levels) {
		dev_pm_genpd_set_performance_state(vdd->pd_dev, 0);
		pm_runtime_put_sync(vdd->pd_dev);
	}
	/* The platform bus detaches a single, directly attached domain. */
	if (vdd->pd_dev->bus != &platform_bus_type)
		dev_pm_domain_detach(vdd->pd_dev, true);
	vdd->pd_dev = NULL;
	vdd->cur_level = vdd->num_levels;
}

static inline int sdm845_attach_vdd_domains(struct device *dev,
					   const struct qcom_cc_desc *desc)
{
	struct clk_vdd_class *vdd;
	struct device *pd;
	int i, ret;

	for (i = 0; i < desc->num_clk_regulators; i++) {
		vdd = desc->clk_regulators[i];
		if (dev->pm_domain && desc->num_clk_regulators == 1) {
			if (of_property_match_string(dev->of_node,
						     "power-domain-names",
						     vdd->class_name) != 0)
				return -EINVAL;
			ret = pm_runtime_set_active(dev);
			if (ret)
				return ret;
			ret = devm_pm_runtime_enable(dev);
			if (ret)
				return ret;
			pd = dev;
		} else {
			pd = dev_pm_domain_attach_by_name(dev, vdd->class_name);
			if (IS_ERR_OR_NULL(pd))
				return dev_err_probe(dev, pd ? PTR_ERR(pd) : -ENODEV,
						     "attach %s domain\n", vdd->class_name);
		}
		vdd->pd_dev = pd;
		ret = devm_add_action_or_reset(dev, sdm845_detach_vdd_domain, vdd);
		if (ret)
			return ret;
	}
	return 0;
}

enum vdd_levels {
	VDD_NONE,
	VDD_MIN,		/* MIN SVS */
	VDD_LOWER,		/* SVS2 */
	VDD_LOW,		/* SVS */
	VDD_LOW_L1,		/* SVSL1 */
	VDD_NOMINAL,		/* NOM */
	VDD_HIGH,		/* TURBO */
	VDD_NUM,
};

static int vdd_corner[] = {
	[VDD_NONE]    = 0,
	[VDD_MIN]     = RPMH_REGULATOR_LEVEL_MIN_SVS,
	[VDD_LOWER]   = RPMH_REGULATOR_LEVEL_LOW_SVS,
	[VDD_LOW]     = RPMH_REGULATOR_LEVEL_SVS,
	[VDD_LOW_L1]  = RPMH_REGULATOR_LEVEL_SVS_L1,
	[VDD_NOMINAL] = RPMH_REGULATOR_LEVEL_NOM,
	[VDD_HIGH]    = RPMH_REGULATOR_LEVEL_TURBO,
};

enum vdd_gx_levels {
	VDD_GX_NONE,
	VDD_GX_MIN,		/* MIN SVS */
	VDD_GX_LOWER,		/* SVS2 */
	VDD_GX_LOW,		/* SVS */
	VDD_GX_LOW_L1,		/* SVSL1 */
	VDD_GX_NOMINAL,		/* NOM */
	VDD_GX_NOMINAL_L1,	/* NOM1 */
	VDD_GX_HIGH,		/* TURBO */
	VDD_GX_HIGH_L1,		/* TURBO1 */
	VDD_GX_NUM,
};

static int vdd_gx_corner[] = {
	[VDD_GX_NONE]		= 0,					/* VDD_GX_NONE */
	[VDD_GX_MIN]		= RPMH_REGULATOR_LEVEL_MIN_SVS,		/* VDD_GX_MIN */
	[VDD_GX_LOWER]		= RPMH_REGULATOR_LEVEL_LOW_SVS,		/* VDD_GX_LOWER */
	[VDD_GX_LOW]		= RPMH_REGULATOR_LEVEL_SVS,		/* VDD_GX_LOW */
	[VDD_GX_LOW_L1]		= RPMH_REGULATOR_LEVEL_SVS_L1,		/* VDD_GX_LOW_L1 */
	[VDD_GX_NOMINAL]	= RPMH_REGULATOR_LEVEL_NOM,		/* VDD_GX_NOMINAL */
	[VDD_GX_NOMINAL_L1]	= RPMH_REGULATOR_LEVEL_NOM_L1,		/* VDD_GX_NOMINAL_L1 */
	[VDD_GX_HIGH]		= RPMH_REGULATOR_LEVEL_TURBO,		/* VDD_GX_HIGH */
	[VDD_GX_HIGH_L1]	= RPMH_REGULATOR_LEVEL_TURBO_L1,	/* VDD_GX_HIGH_L1 */
};

#endif
