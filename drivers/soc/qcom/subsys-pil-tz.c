// SPDX-License-Identifier: GPL-2.0-only
/*
 * SDM845 4.19 PIL/PAS compatibility for the ported msm_vidc driver.
 * The resource and proxy-vote ordering follows the 4.19 subsys-pil-tz
 * driver; firmware loading uses the 5.15 SCM and MDT loader helpers.
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/firmware.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/workqueue.h>

#include <platform/linux/qcom_scm.h>
#include <platform/linux/soc/qcom/mdt_loader.h>
#include <soc/qcom/subsystem_restart.h>

#define XO_FREQ		19200000
#define PROXY_TIMEOUT_MS	100

struct pil_reg_info {
	struct regulator *reg;
	int uV;
	int uA;
};

struct pil_tz_data {
	struct list_head list;
	struct device *dev;
	const char *name;
	char fw_name[256];
	u32 pas_id;
	unsigned int proxy_timeout_ms;
	bool keep_proxy_regs_on;
	struct pil_reg_info *regs;
	int reg_count;
	struct pil_reg_info *proxy_regs;
	int proxy_reg_count;
	struct clk **clks;
	int clk_count;
	struct clk **proxy_clks;
	int proxy_clk_count;
	int refcount;
	bool booted;
	bool proxy_voted;
	struct mutex lock;
	struct delayed_work proxy_unvote_work;
};

static LIST_HEAD(pil_tz_list);
static DEFINE_MUTEX(pil_tz_list_lock);

static int of_read_clocks(struct device *dev, struct clk ***clks_ref,
			  const char *propname)
{
	int count, i, len;
	struct clk **clks;

	if (!of_find_property(dev->of_node, propname, &len))
		return 0;

	count = of_property_count_strings(dev->of_node, propname);
	if (count < 0) {
		dev_err(dev, "Failed to get clock names from %s\n", propname);
		return -EINVAL;
	}

	clks = devm_kzalloc(dev, sizeof(*clks) * count, GFP_KERNEL);
	if (!clks)
		return -ENOMEM;

	for (i = 0; i < count; i++) {
		const char *clock_name;
		char clock_freq_name[50];
		u32 clock_rate = XO_FREQ;

		of_property_read_string_index(dev->of_node, propname, i,
					      &clock_name);
		snprintf(clock_freq_name, sizeof(clock_freq_name),
			 "qcom,%s-freq", clock_name);
		if (of_find_property(dev->of_node, clock_freq_name, &len)) {
			if (of_property_read_u32(dev->of_node, clock_freq_name,
						 &clock_rate)) {
				dev_err(dev, "Failed to read %s clock's freq\n",
					clock_freq_name);
				return -EINVAL;
			}
		}

		clks[i] = devm_clk_get(dev, clock_name);
		if (IS_ERR(clks[i])) {
			int rc = PTR_ERR(clks[i]);

			if (rc != -EPROBE_DEFER)
				dev_err(dev, "Failed to get %s clock\n",
					clock_name);
			return rc;
		}

		if (clk_get_rate(clks[i]) == 0)
			clk_set_rate(clks[i],
				     clk_round_rate(clks[i], clock_rate));
	}

	*clks_ref = clks;
	return count;
}

static int of_read_regs(struct device *dev, struct pil_reg_info **regs_ref,
			const char *propname)
{
	int count, i, len, rc;
	struct pil_reg_info *regs;

	if (!of_find_property(dev->of_node, propname, &len))
		return 0;

	count = of_property_count_strings(dev->of_node, propname);
	if (count < 0) {
		dev_err(dev, "Failed to get regulator names from %s\n",
			propname);
		return -EINVAL;
	}

	regs = devm_kzalloc(dev, sizeof(*regs) * count, GFP_KERNEL);
	if (!regs)
		return -ENOMEM;

	for (i = 0; i < count; i++) {
		const char *reg_name;
		char reg_uV_uA_name[50];
		u32 vdd_uV_uA[2];

		of_property_read_string_index(dev->of_node, propname, i,
					      &reg_name);
		regs[i].reg = devm_regulator_get(dev, reg_name);
		if (IS_ERR(regs[i].reg)) {
			rc = PTR_ERR(regs[i].reg);
			if (rc != -EPROBE_DEFER)
				dev_err(dev, "Failed to get %s regulator\n",
					reg_name);
			return rc;
		}

		rc = snprintf(reg_uV_uA_name, sizeof(reg_uV_uA_name),
			      "qcom,%s-uV-uA", reg_name);
		if (rc >= sizeof(reg_uV_uA_name))
			return -EINVAL;

		if (!of_find_property(dev->of_node, reg_uV_uA_name, &len))
			continue;

		if (len / sizeof(vdd_uV_uA[0]) != 2)
			return -EINVAL;

		rc = of_property_read_u32_array(dev->of_node, reg_uV_uA_name,
						vdd_uV_uA, 2);
		if (rc)
			return rc;

		regs[i].uV = vdd_uV_uA[0];
		regs[i].uA = vdd_uV_uA[1];
	}

	*regs_ref = regs;
	return count;
}

static int enable_regulators(struct pil_tz_data *d,
			     struct pil_reg_info *regs, int reg_count)
{
	int i, rc;

	for (i = 0; i < reg_count; i++) {
		rc = regulator_set_voltage(regs[i].reg, regs[i].uV, INT_MAX);
		if (regs[i].uV > 0 && rc) {
			dev_err(d->dev, "Failed to request voltage(rc:%d)\n",
				rc);
			return rc;
		}

		rc = regulator_set_load(regs[i].reg, regs[i].uA);
		if (regs[i].uA > 0 && rc < 0) {
			dev_err(d->dev, "Failed to set regulator mode(rc:%d)\n",
				rc);
			return rc;
		}

		rc = regulator_enable(regs[i].reg);
		if (rc) {
			dev_err(d->dev, "Regulator enable failed(rc:%d)\n", rc);
			return rc;
		}
	}

	return 0;
}

static void disable_regulators(struct pil_tz_data *d,
			       struct pil_reg_info *regs, int reg_count)
{
	int i;

	for (i = 0; i < reg_count; i++) {
		if (regs[i].uV > 0)
			regulator_set_voltage(regs[i].reg, 0, INT_MAX);
		if (regs[i].uA > 0)
			regulator_set_load(regs[i].reg, 0);
		regulator_disable(regs[i].reg);
	}
}

static int prepare_enable_clocks(struct device *dev, struct clk **clks,
				 int clk_count)
{
	int i, rc;

	for (i = 0; i < clk_count; i++) {
		rc = clk_prepare_enable(clks[i]);
		if (rc) {
			dev_err(dev, "Clock enable failed(rc:%d)\n", rc);
			while (--i >= 0)
				clk_disable_unprepare(clks[i]);
			return rc;
		}
	}

	return 0;
}

static void disable_unprepare_clocks(struct clk **clks, int clk_count)
{
	while (--clk_count >= 0)
		clk_disable_unprepare(clks[clk_count]);
}

static int pil_make_proxy_vote(struct pil_tz_data *d)
{
	int rc;

	rc = enable_regulators(d, d->proxy_regs, d->proxy_reg_count);
	if (rc)
		return rc;

	rc = prepare_enable_clocks(d->dev, d->proxy_clks,
				   d->proxy_clk_count);
	if (rc) {
		disable_regulators(d, d->proxy_regs, d->proxy_reg_count);
		return rc;
	}

	d->proxy_voted = true;
	return 0;
}

static void pil_remove_proxy_vote(struct pil_tz_data *d)
{
	if (!d->proxy_voted)
		return;

	disable_unprepare_clocks(d->proxy_clks, d->proxy_clk_count);
	disable_regulators(d, d->proxy_regs, d->proxy_reg_count);
	d->proxy_voted = false;
}

static void pil_proxy_unvote_work(struct work_struct *work)
{
	struct delayed_work *delayed = to_delayed_work(work);
	struct pil_tz_data *d = container_of(delayed, struct pil_tz_data,
					     proxy_unvote_work);

	mutex_lock(&d->lock);
	if (d->booted)
		pil_remove_proxy_vote(d);
	mutex_unlock(&d->lock);
}

static int pil_boot_firmware(struct pil_tz_data *d, const char *fw_name)
{
	struct device_node *node;
	struct resource res;
	const struct firmware *fw = NULL;
	char file_name[64];
	void *mem_va;
	int rc;

	if (fw_name)
		strscpy(d->fw_name, fw_name, sizeof(d->fw_name));

	if (!qcom_scm_is_available())
		return -EPROBE_DEFER;

	rc = pil_make_proxy_vote(d);
	if (rc)
		return rc;

	snprintf(file_name, sizeof(file_name), "%s.mdt", d->fw_name);

	node = of_parse_phandle(d->dev->of_node, "memory-region", 0);
	if (!node) {
		dev_err(d->dev, "no memory-region specified\n");
		rc = -EINVAL;
		goto err_proxy;
	}
	rc = of_address_to_resource(node, 0, &res);
	of_node_put(node);
	if (rc)
		goto err_proxy;

	mem_va = memremap(res.start, resource_size(&res), MEMREMAP_WC);
	if (!mem_va) {
		dev_err(d->dev, "unable to map firmware region\n");
		rc = -ENOMEM;
		goto err_proxy;
	}

	rc = request_firmware(&fw, file_name, d->dev);
	if (rc) {
		dev_err(d->dev, "Failed to locate %s (rc:%d)\n",
			file_name, rc);
		memunmap(mem_va);
		goto err_proxy;
	}

	rc = qcom_mdt_load(d->dev, fw, file_name, d->pas_id, mem_va,
			   res.start, resource_size(&res), NULL);
	release_firmware(fw);
	memunmap(mem_va);
	if (rc) {
		dev_err(d->dev, "Failed to load %s (rc:%d)\n", file_name, rc);
		goto err_proxy;
	}

	rc = enable_regulators(d, d->regs, d->reg_count);
	if (rc)
		goto err_proxy;

	rc = prepare_enable_clocks(d->dev, d->clks, d->clk_count);
	if (rc) {
		disable_regulators(d, d->regs, d->reg_count);
		goto err_proxy;
	}

	rc = qcom_scm_pas_auth_and_reset(d->pas_id);
	if (rc) {
		dev_err(d->dev, "Failed to authenticate/reset %s (rc:%d)\n",
			d->name, rc);
		disable_unprepare_clocks(d->clks, d->clk_count);
		disable_regulators(d, d->regs, d->reg_count);
		goto err_proxy;
	}

	d->booted = true;
	schedule_delayed_work(&d->proxy_unvote_work,
			      msecs_to_jiffies(d->proxy_timeout_ms));
	return 0;

err_proxy:
	pil_remove_proxy_vote(d);
	return rc;
}

static void pil_shutdown_firmware(struct pil_tz_data *d)
{
	if (!d->booted) {
		pil_remove_proxy_vote(d);
		return;
	}

	if (!pil_make_proxy_vote(d))
		qcom_scm_pas_shutdown(d->pas_id);
	pil_remove_proxy_vote(d);

	disable_unprepare_clocks(d->clks, d->clk_count);
	disable_regulators(d, d->regs, d->reg_count);
	d->booted = false;
}

void *subsystem_get_with_fwname(const char *name, const char *fw_name)
{
	struct pil_tz_data *d;

	if (!name)
		return ERR_PTR(-EINVAL);

	mutex_lock(&pil_tz_list_lock);
	list_for_each_entry(d, &pil_tz_list, list) {
		if (!strcmp(d->name, name)) {
			int rc = 0;

			mutex_lock(&d->lock);
			if (!d->refcount)
				rc = pil_boot_firmware(d, fw_name);
			if (!rc)
				d->refcount++;
			mutex_unlock(&d->lock);
			mutex_unlock(&pil_tz_list_lock);
			return rc ? ERR_PTR(rc) : d;
		}
	}
	mutex_unlock(&pil_tz_list_lock);

	return ERR_PTR(-ENODEV);
}
EXPORT_SYMBOL(subsystem_get_with_fwname);

void subsystem_put(void *subsystem)
{
	struct pil_tz_data *d = subsystem;
	bool last = false;

	if (IS_ERR_OR_NULL(d))
		return;

	mutex_lock(&pil_tz_list_lock);
	list_for_each_entry(d, &pil_tz_list, list) {
		if (d == subsystem) {
			mutex_lock(&d->lock);
			if (WARN_ON(!d->refcount)) {
				mutex_unlock(&d->lock);
				break;
			}
			last = !--d->refcount;
			mutex_unlock(&d->lock);
			break;
		}
	}
	if (last) {
		cancel_delayed_work_sync(&d->proxy_unvote_work);
		mutex_lock(&d->lock);
		if (!d->refcount)
			pil_shutdown_firmware(d);
		mutex_unlock(&d->lock);
	}
	mutex_unlock(&pil_tz_list_lock);
}
EXPORT_SYMBOL(subsystem_put);

int subsystem_crashed(const char *name)
{
	pr_err("PIL subsystem %s crashed\n", name ?: "unknown");
	return 0;
}
EXPORT_SYMBOL(subsystem_crashed);

static int pil_tz_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pil_tz_data *d;
	int rc;

	d = devm_kzalloc(dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;

	d->dev = dev;
	mutex_init(&d->lock);
	INIT_DELAYED_WORK(&d->proxy_unvote_work, pil_proxy_unvote_work);

	rc = of_property_read_string(dev->of_node, "qcom,firmware-name",
				     &d->name);
	if (rc)
		return rc;

	rc = of_property_read_u32(dev->of_node, "qcom,pas-id", &d->pas_id);
	if (rc)
		return rc;

	d->proxy_timeout_ms = PROXY_TIMEOUT_MS;
	of_property_read_u32(dev->of_node, "qcom,proxy-timeout-ms",
			     &d->proxy_timeout_ms);
	d->keep_proxy_regs_on = of_property_read_bool(dev->of_node,
						      "qcom,keep-proxy-regs-on");

	rc = of_read_clocks(dev, &d->clks, "qcom,active-clock-names");
	if (rc < 0)
		return rc;
	d->clk_count = rc;

	rc = of_read_clocks(dev, &d->proxy_clks, "qcom,proxy-clock-names");
	if (rc < 0)
		return rc;
	d->proxy_clk_count = rc;

	rc = of_read_regs(dev, &d->regs, "qcom,active-reg-names");
	if (rc < 0)
		return rc;
	d->reg_count = rc;

	rc = of_read_regs(dev, &d->proxy_regs, "qcom,proxy-reg-names");
	if (rc < 0)
		return rc;
	d->proxy_reg_count = rc;

	mutex_lock(&pil_tz_list_lock);
	list_add_tail(&d->list, &pil_tz_list);
	mutex_unlock(&pil_tz_list_lock);

	platform_set_drvdata(pdev, d);
	dev_info(dev, "PIL %s ready (pas-id %u)\n", d->name, d->pas_id);
	return 0;
}

static int pil_tz_remove(struct platform_device *pdev)
{
	struct pil_tz_data *d = platform_get_drvdata(pdev);

	cancel_delayed_work_sync(&d->proxy_unvote_work);
	mutex_lock(&pil_tz_list_lock);
	list_del(&d->list);
	mutex_unlock(&pil_tz_list_lock);
	mutex_lock(&d->lock);
	if (!d->refcount)
		pil_shutdown_firmware(d);
	mutex_unlock(&d->lock);
	return 0;
}

static const struct of_device_id pil_tz_match_table[] = {
	{ .compatible = "qcom,pil-tz-generic" },
	{}
};

static struct platform_driver pil_tz_driver = {
	.probe = pil_tz_probe,
	.remove = pil_tz_remove,
	.driver = {
		.name = "subsys-pil-tz",
		.of_match_table = pil_tz_match_table,
	},
};

static int __init pil_tz_init(void)
{
	return platform_driver_register(&pil_tz_driver);
}
module_init(pil_tz_init);

static void __exit pil_tz_exit(void)
{
	platform_driver_unregister(&pil_tz_driver);
}
module_exit(pil_tz_exit);

MODULE_DESCRIPTION("SDM845 PIL/PAS compatibility for msm_vidc");
MODULE_LICENSE("GPL v2");
