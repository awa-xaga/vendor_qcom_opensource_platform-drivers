// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2012-2016 Synaptics Incorporated
 */
#include <linux/fs.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/kstrtox.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/pm_wakeup.h>
#include <linux/proc_fs.h>
#include <linux/rmi.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/msm_drm_notify.h>
#include "rmi_driver.h"
#include "rmi_2d_sensor.h"

enum rmi_f12_object_type {
	RMI_F12_OBJECT_NONE			= 0x00,
	RMI_F12_OBJECT_FINGER			= 0x01,
	RMI_F12_OBJECT_STYLUS			= 0x02,
	RMI_F12_OBJECT_PALM			= 0x03,
	RMI_F12_OBJECT_UNCLASSIFIED		= 0x04,
	RMI_F12_OBJECT_GLOVED_FINGER		= 0x06,
	RMI_F12_OBJECT_NARROW_OBJECT		= 0x07,
	RMI_F12_OBJECT_HAND_EDGE		= 0x08,
	RMI_F12_OBJECT_COVER			= 0x0A,
	RMI_F12_OBJECT_STYLUS_2			= 0x0B,
	RMI_F12_OBJECT_ERASER			= 0x0C,
	RMI_F12_OBJECT_SMALL_OBJECT		= 0x0D,
};

#define F12_DATA1_BYTES_PER_OBJ			8

/* OnePlus S3706/S3706B low-power double-tap support */
#define RMI_F12_S3706_GESTURE_CTRL_OFFSET	0x06
#define RMI_F12_GESTURE_DATA_ADDR		0x000a
#define RMI_F12_GESTURE_DATA_LEN		5
#define RMI_F12_DTAP_DETECT			0x03
#define RMI_F12_GESTURE_CTRL_BIT		BIT(1)
#define RMI_F12_DT2W_PROC_DIR			"touchpanel"
#define RMI_F12_DT2W_PROC_NAME			"double_tap_enable"

struct f12_data {
	struct rmi_2d_sensor sensor;
	struct rmi_2d_sensor_platform_data sensor_pdata;
	bool has_dribble;

	u16 data_addr;

	struct rmi_register_descriptor query_reg_desc;
	struct rmi_register_descriptor control_reg_desc;
	struct rmi_register_descriptor data_reg_desc;

	/* F12 Data1 describes sensed objects */
	const struct rmi_register_desc_item *data1;
	u16 data1_offset;

	/* F12 Data5 describes finger ACM */
	const struct rmi_register_desc_item *data5;
	u16 data5_offset;

	/* F12 Data5 describes Pen */
	const struct rmi_register_desc_item *data6;
	u16 data6_offset;


	/* F12 Data9 reports relative data */
	const struct rmi_register_desc_item *data9;
	u16 data9_offset;

	const struct rmi_register_desc_item *data15;
	u16 data15_offset;

	unsigned long *abs_mask;
	unsigned long *rel_mask;

	struct mutex dt2w_lock;
	bool dt2w_supported;
	bool dt2w_enabled;
	bool dt2w_display_off;
	bool gesture_active;
	u16 gesture_ctrl_addr;
	u16 gesture_data_addr;
	struct proc_dir_entry *proc_dir;
	struct proc_dir_entry *proc_entry;
	struct notifier_block drm_nb;
	struct wakeup_source *dt2w_ws;
};

static int rmi_f12_read_sensor_tuning(struct f12_data *f12)
{
	const struct rmi_register_desc_item *item;
	struct rmi_2d_sensor *sensor = &f12->sensor;
	struct rmi_function *fn = sensor->fn;
	struct rmi_device *rmi_dev = fn->rmi_dev;
	int ret;
	int offset;
	u8 buf[15];
	int pitch_x = 0;
	int pitch_y = 0;
	int rx_receivers = 0;
	int tx_receivers = 0;

	item = rmi_get_register_desc_item(&f12->control_reg_desc, 8);
	if (!item) {
		dev_err(&fn->dev,
			"F12 does not have the sensor tuning control register\n");
		return -ENODEV;
	}

	offset = rmi_register_desc_calc_reg_offset(&f12->control_reg_desc, 8);

	if (item->reg_size > sizeof(buf)) {
		dev_err(&fn->dev,
			"F12 control8 should be no bigger than %zd bytes, not: %ld\n",
			sizeof(buf), item->reg_size);
		return -ENODEV;
	}

	ret = rmi_read_block(rmi_dev, fn->fd.control_base_addr + offset, buf,
				item->reg_size);
	if (ret)
		return ret;

	offset = 0;
	if (rmi_register_desc_has_subpacket(item, 0)) {
		sensor->max_x = (buf[offset + 1] << 8) | buf[offset];
		sensor->max_y = (buf[offset + 3] << 8) | buf[offset + 2];
		offset += 4;
	}

	rmi_dbg(RMI_DEBUG_FN, &fn->dev, "%s: max_x: %d max_y: %d\n", __func__,
		sensor->max_x, sensor->max_y);

	if (rmi_register_desc_has_subpacket(item, 1)) {
		pitch_x = (buf[offset + 1] << 8) | buf[offset];
		pitch_y	= (buf[offset + 3] << 8) | buf[offset + 2];
		offset += 4;
	}

	if (rmi_register_desc_has_subpacket(item, 2)) {
		/* Units 1/128 sensor pitch */
		rmi_dbg(RMI_DEBUG_FN, &fn->dev,
			"%s: Inactive Border xlo:%d xhi:%d ylo:%d yhi:%d\n",
			__func__,
			buf[offset], buf[offset + 1],
			buf[offset + 2], buf[offset + 3]);

		offset += 4;
	}

	if (rmi_register_desc_has_subpacket(item, 3)) {
		rx_receivers = buf[offset];
		tx_receivers = buf[offset + 1];
		offset += 2;
	}

	/* Skip over sensor flags */
	if (rmi_register_desc_has_subpacket(item, 4))
		offset += 1;

	sensor->x_mm = (pitch_x * rx_receivers) >> 12;
	sensor->y_mm = (pitch_y * tx_receivers) >> 12;

	rmi_dbg(RMI_DEBUG_FN, &fn->dev, "%s: x_mm: %d y_mm: %d\n", __func__,
		sensor->x_mm, sensor->y_mm);

	return 0;
}

static void rmi_f12_process_objects(struct f12_data *f12, u8 *data1, int size)
{
	int i;
	struct rmi_2d_sensor *sensor = &f12->sensor;
	int objects = f12->data1->num_subpackets;

	if ((f12->data1->num_subpackets * F12_DATA1_BYTES_PER_OBJ) > size)
		objects = size / F12_DATA1_BYTES_PER_OBJ;

	for (i = 0; i < objects; i++) {
		struct rmi_2d_sensor_abs_object *obj = &sensor->objs[i];

		obj->type = RMI_2D_OBJECT_NONE;
		obj->mt_tool = MT_TOOL_FINGER;

		switch (data1[0]) {
		case RMI_F12_OBJECT_FINGER:
			obj->type = RMI_2D_OBJECT_FINGER;
			break;
		case RMI_F12_OBJECT_STYLUS:
			obj->type = RMI_2D_OBJECT_STYLUS;
			obj->mt_tool = MT_TOOL_PEN;
			break;
		case RMI_F12_OBJECT_PALM:
			obj->type = RMI_2D_OBJECT_PALM;
			obj->mt_tool = MT_TOOL_PALM;
			break;
		case RMI_F12_OBJECT_UNCLASSIFIED:
			obj->type = RMI_2D_OBJECT_UNCLASSIFIED;
			break;
		}

		obj->x = (data1[2] << 8) | data1[1];
		obj->y = (data1[4] << 8) | data1[3];
		obj->z = data1[5];
		obj->wx = data1[6];
		obj->wy = data1[7];

		rmi_2d_sensor_abs_process(sensor, obj, i);

		data1 += F12_DATA1_BYTES_PER_OBJ;
	}

	if (sensor->kernel_tracking)
		input_mt_assign_slots(sensor->input,
				      sensor->tracking_slots,
				      sensor->tracking_pos,
				      sensor->nbr_fingers,
				      sensor->dmax);

	for (i = 0; i < objects; i++)
		rmi_2d_sensor_abs_report(sensor, &sensor->objs[i], i);
}

static void rmi_f12_release_touches(struct f12_data *f12)
{
	struct rmi_2d_sensor *sensor = &f12->sensor;
	struct input_dev *input = sensor->input;
	int i;

	if (!input || !sensor->report_abs)
		return;

	for (i = 0; i < sensor->nbr_fingers; i++) {
		input_mt_slot(input, i);
		input_mt_report_slot_state(input, MT_TOOL_FINGER, false);
	}
	input_mt_sync_frame(input);
	input_sync(input);
}

static int rmi_f12_update_gesture_bit(struct f12_data *f12, bool enable)
{
	struct rmi_function *fn = f12->sensor.fn;
	struct rmi_device *rmi_dev = fn->rmi_dev;
	u8 buf[3];
	int ret;

	ret = rmi_read_block(rmi_dev, f12->gesture_ctrl_addr, buf, sizeof(buf));
	if (ret) {
		dev_err(&fn->dev, "Failed to read gesture control: %d\n", ret);
		return ret;
	}

	if (enable)
		buf[2] |= RMI_F12_GESTURE_CTRL_BIT;
	else
		buf[2] &= ~RMI_F12_GESTURE_CTRL_BIT;

	ret = rmi_write_block(rmi_dev, f12->gesture_ctrl_addr, buf,
			      sizeof(buf));
	if (ret)
		dev_err(&fn->dev, "Failed to write gesture control: %d\n", ret);

	return ret;
}

static int rmi_f12_enter_gesture_locked(struct f12_data *f12)
{
	struct rmi_function *fn = f12->sensor.fn;
	int ret;

	if (f12->gesture_active)
		return 0;

	rmi_f12_release_touches(f12);
	ret = rmi_f12_update_gesture_bit(f12, true);
	if (ret)
		return ret;

	f12->gesture_active = true;
	dev_info(&fn->dev, "OnePlus double-tap gesture mode enabled\n");
	return 0;
}

static int rmi_f12_exit_gesture_locked(struct f12_data *f12)
{
	struct rmi_function *fn = f12->sensor.fn;
	struct rmi_2d_sensor *sensor = &f12->sensor;
	int ret;
	int drain_ret;

	if (!f12->gesture_active)
		return 0;

	ret = rmi_f12_update_gesture_bit(f12, false);
	if (ret)
		dev_warn(&fn->dev, "Failed to leave gesture mode: %d\n", ret);

	/* Drain any pending F12 attention data after leaving gesture mode. */
	if (f12->data_addr && sensor->data_pkt && sensor->pkt_size) {
		drain_ret = rmi_read_block(fn->rmi_dev, f12->data_addr,
					   sensor->data_pkt, sensor->pkt_size);
		if (drain_ret)
			dev_dbg(&fn->dev, "Failed to drain F12 data: %d\n",
				drain_ret);
	}

	f12->gesture_active = false;
	dev_info(&fn->dev, "OnePlus double-tap gesture mode disabled\n");
	return ret;
}

static void rmi_f12_handle_gesture_locked(struct f12_data *f12)
{
	struct rmi_function *fn = f12->sensor.fn;
	struct input_dev *input = f12->sensor.input;
	u8 buf[RMI_F12_GESTURE_DATA_LEN];
	int ret;

	ret = rmi_read_block(fn->rmi_dev, f12->gesture_data_addr, buf,
			     sizeof(buf));
	if (ret) {
		dev_err(&fn->dev, "Failed to read gesture data: %d\n", ret);
		return;
	}

	if (buf[0] != RMI_F12_DTAP_DETECT) {
		if (buf[0])
			dev_dbg(&fn->dev, "Ignoring touch gesture 0x%02x\n",
				buf[0]);
		return;
	}

	dev_info(&fn->dev, "Double tap detected\n");
	if (f12->dt2w_ws)
		__pm_wakeup_event(f12->dt2w_ws, 2000);

	input_report_key(input, KEY_WAKEUP, 1);
	input_sync(input);
	input_report_key(input, KEY_WAKEUP, 0);
	input_sync(input);
}

static ssize_t rmi_f12_dt2w_read(struct file *file, char __user *user_buf,
				 size_t count, loff_t *ppos)
{
	struct f12_data *f12 = PDE_DATA(file_inode(file));
	char buf[4];
	int len;

	if (!f12)
		return -ENODEV;

	mutex_lock(&f12->dt2w_lock);
	len = scnprintf(buf, sizeof(buf), "%d\n",
			f12->dt2w_enabled ? 1 : 0);
	mutex_unlock(&f12->dt2w_lock);

	return simple_read_from_buffer(user_buf, count, ppos, buf, len);
}

static ssize_t rmi_f12_dt2w_write(struct file *file,
				  const char __user *user_buf, size_t count,
				  loff_t *ppos)
{
	struct f12_data *f12 = PDE_DATA(file_inode(file));
	char buf[16];
	int ret;
	int val;

	if (!f12)
		return -ENODEV;
	if (!count || count >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, user_buf, count))
		return -EFAULT;
	buf[count] = '\0';

	ret = kstrtoint(buf, 10, &val);
	if (ret)
		return ret;
	val = !!val;

	mutex_lock(&f12->dt2w_lock);
	if (f12->dt2w_enabled != val) {
		f12->dt2w_enabled = val;
		if (f12->dt2w_display_off) {
			if (val)
				rmi_f12_enter_gesture_locked(f12);
			else
				rmi_f12_exit_gesture_locked(f12);
		}
		dev_info(&f12->sensor.fn->dev, "Double-tap wake %s\n",
			 val ? "enabled" : "disabled");
	}
	mutex_unlock(&f12->dt2w_lock);

	return count;
}

static const struct proc_ops rmi_f12_dt2w_proc_ops = {
	.proc_read = rmi_f12_dt2w_read,
	.proc_write = rmi_f12_dt2w_write,
	.proc_lseek = default_llseek,
};

static int rmi_f12_dt2w_drm_notify(struct notifier_block *nb,
				   unsigned long event, void *data)
{
	struct f12_data *f12 = container_of(nb, struct f12_data, drm_nb);
	struct msm_drm_notifier *evdata = data;
	int blank;

	if (!evdata || evdata->id != MSM_DRM_PRIMARY_DISPLAY ||
	    !evdata->data)
		return NOTIFY_OK;
	if (event != MSM_DRM_EARLY_EVENT_BLANK &&
	    event != MSM_DRM_EVENT_BLANK)
		return NOTIFY_OK;

	blank = *(int *)evdata->data;
	mutex_lock(&f12->dt2w_lock);
	if (blank == MSM_DRM_BLANK_POWERDOWN) {
		if (!f12->dt2w_display_off) {
			f12->dt2w_display_off = true;
			if (f12->dt2w_enabled)
				rmi_f12_enter_gesture_locked(f12);
		}
	} else if (blank == MSM_DRM_BLANK_UNBLANK) {
		if (f12->dt2w_display_off) {
			f12->dt2w_display_off = false;
			if (f12->gesture_active)
				rmi_f12_exit_gesture_locked(f12);
		}
	}
	mutex_unlock(&f12->dt2w_lock);

	return NOTIFY_OK;
}

static int rmi_f12_dt2w_init(struct f12_data *f12)
{
	struct rmi_function *fn = f12->sensor.fn;
	struct rmi_device *rmi_dev = fn->rmi_dev;
	struct rmi_driver_data *drvdata = dev_get_drvdata(&rmi_dev->dev);
	struct device_node *np = rmi_dev->xport->dev->of_node;
	const char *product;
	int ret;

	if (!np || !of_property_read_bool(np, "oneplus,double-tap-wake"))
		return 0;

	if (!drvdata->f01_container ||
	    !drvdata->f01_container->dev.driver) {
		dev_warn(&fn->dev, "F01 is not ready for double-tap wake\n");
		return -ENODEV;
	}

	product = rmi_f01_get_product_ID(drvdata->f01_container);
	if (!product || strncmp(product, "S3706", 5)) {
		dev_info(&fn->dev, "Double-tap wake unsupported on %s\n",
			 product ? product : "unknown touch controller");
		return -ENODEV;
	}

	mutex_init(&f12->dt2w_lock);
	f12->gesture_ctrl_addr = fn->fd.control_base_addr +
				 RMI_F12_S3706_GESTURE_CTRL_OFFSET;
	f12->gesture_data_addr = RMI_F12_GESTURE_DATA_ADDR;
	f12->dt2w_display_off = false;
	f12->dt2w_enabled = false;
	f12->gesture_active = false;

	f12->dt2w_ws = wakeup_source_register(&rmi_dev->dev, "rmi-dt2w");
	if (!f12->dt2w_ws)
		dev_warn(&fn->dev, "Failed to register double-tap wake source\n");

	input_set_capability(f12->sensor.input, EV_KEY, KEY_WAKEUP);

	f12->proc_dir = proc_mkdir(RMI_F12_DT2W_PROC_DIR, NULL);
	if (!f12->proc_dir) {
		ret = -ENOMEM;
		goto err;
	}

	f12->proc_entry = proc_create_data(RMI_F12_DT2W_PROC_NAME, 0666,
					   f12->proc_dir,
					   &rmi_f12_dt2w_proc_ops, f12);
	if (!f12->proc_entry) {
		ret = -ENOMEM;
		goto err;
	}

	f12->drm_nb.notifier_call = rmi_f12_dt2w_drm_notify;
	ret = msm_drm_register_client(&f12->drm_nb);
	if (ret)
		goto err;

	f12->dt2w_supported = true;
	dev_info(&fn->dev,
		 "OnePlus double-tap wake ready (ctrl %#x, data %#x)\n",
		 f12->gesture_ctrl_addr, f12->gesture_data_addr);
	return 0;

err:
	dev_warn(&fn->dev, "Failed to initialize double-tap wake: %d\n", ret);
	if (f12->proc_dir) {
		proc_remove(f12->proc_dir);
		f12->proc_dir = NULL;
		f12->proc_entry = NULL;
	}
	if (f12->dt2w_ws) {
		wakeup_source_unregister(f12->dt2w_ws);
		f12->dt2w_ws = NULL;
	}
	return ret;
}

static void rmi_f12_dt2w_remove(struct f12_data *f12)
{
	struct rmi_function *fn = f12->sensor.fn;

	if (!f12->dt2w_supported)
		return;

	msm_drm_unregister_client(&f12->drm_nb);

	mutex_lock(&f12->dt2w_lock);
	f12->dt2w_enabled = false;
	if (f12->gesture_active)
		rmi_f12_exit_gesture_locked(f12);
	f12->dt2w_supported = false;
	mutex_unlock(&f12->dt2w_lock);

	if (f12->proc_dir) {
		proc_remove(f12->proc_dir);
		f12->proc_dir = NULL;
		f12->proc_entry = NULL;
	}
	if (f12->dt2w_ws) {
		wakeup_source_unregister(f12->dt2w_ws);
		f12->dt2w_ws = NULL;
	}

	dev_info(&fn->dev, "OnePlus double-tap wake removed\n");
}

bool rmi_f12_is_gesture_active(struct rmi_device *rmi_dev)
{
	struct rmi_function *fn = rmi_find_function(rmi_dev, 0x12);
	struct f12_data *f12;
	bool active = false;

	if (!fn || !fn->dev.driver)
		return false;

	f12 = dev_get_drvdata(&fn->dev);
	if (!f12 || !f12->dt2w_supported)
		return false;

	mutex_lock(&f12->dt2w_lock);
	active = f12->gesture_active;
	mutex_unlock(&f12->dt2w_lock);

	return active;
}
EXPORT_SYMBOL_GPL(rmi_f12_is_gesture_active);

static irqreturn_t rmi_f12_attention(int irq, void *ctx)
{
	int retval;
	struct rmi_function *fn = ctx;
	struct rmi_device *rmi_dev = fn->rmi_dev;
	struct rmi_driver_data *drvdata = dev_get_drvdata(&rmi_dev->dev);
	struct f12_data *f12 = dev_get_drvdata(&fn->dev);
	struct rmi_2d_sensor *sensor = &f12->sensor;
	int valid_bytes = sensor->pkt_size;
	bool dt2w_locked = false;

	if (f12->dt2w_supported) {
		mutex_lock(&f12->dt2w_lock);
		dt2w_locked = true;
		if (f12->gesture_active) {
			rmi_f12_handle_gesture_locked(f12);
			mutex_unlock(&f12->dt2w_lock);
			return IRQ_HANDLED;
		}
	}

	if (drvdata->attn_data.data) {
		if (sensor->attn_size > drvdata->attn_data.size)
			valid_bytes = drvdata->attn_data.size;
		else
			valid_bytes = sensor->attn_size;
		memcpy(sensor->data_pkt, drvdata->attn_data.data,
			valid_bytes);
		drvdata->attn_data.data += valid_bytes;
		drvdata->attn_data.size -= valid_bytes;
	} else {
		retval = rmi_read_block(rmi_dev, f12->data_addr,
					sensor->data_pkt, sensor->pkt_size);
		if (retval < 0) {
			dev_err(&fn->dev, "Failed to read object data. Code: %d.\n",
				retval);
			if (dt2w_locked)
				mutex_unlock(&f12->dt2w_lock);
			return IRQ_RETVAL(retval);
		}
	}

	if (f12->data1)
		rmi_f12_process_objects(f12,
			&sensor->data_pkt[f12->data1_offset], valid_bytes);

	input_mt_sync_frame(sensor->input);

	if (dt2w_locked)
		mutex_unlock(&f12->dt2w_lock);

	return IRQ_HANDLED;
}

static int rmi_f12_write_control_regs(struct rmi_function *fn)
{
	int ret;
	const struct rmi_register_desc_item *item;
	struct rmi_device *rmi_dev = fn->rmi_dev;
	struct f12_data *f12 = dev_get_drvdata(&fn->dev);
	int control_size;
	char buf[3];
	u16 control_offset = 0;
	u8 subpacket_offset = 0;

	if (f12->has_dribble
	    && (f12->sensor.dribble != RMI_REG_STATE_DEFAULT)) {
		item = rmi_get_register_desc_item(&f12->control_reg_desc, 20);
		if (item) {
			control_offset = rmi_register_desc_calc_reg_offset(
						&f12->control_reg_desc, 20);

			/*
			 * The byte containing the EnableDribble bit will be
			 * in either byte 0 or byte 2 of control 20. Depending
			 * on the existence of subpacket 0. If control 20 is
			 * larger then 3 bytes, just read the first 3.
			 */
			control_size = min(item->reg_size, 3UL);

			ret = rmi_read_block(rmi_dev, fn->fd.control_base_addr
					+ control_offset, buf, control_size);
			if (ret)
				return ret;

			if (rmi_register_desc_has_subpacket(item, 0))
				subpacket_offset += 1;

			switch (f12->sensor.dribble) {
			case RMI_REG_STATE_OFF:
				buf[subpacket_offset] &= ~BIT(2);
				break;
			case RMI_REG_STATE_ON:
				buf[subpacket_offset] |= BIT(2);
				break;
			case RMI_REG_STATE_DEFAULT:
			default:
				break;
			}

			ret = rmi_write_block(rmi_dev,
				fn->fd.control_base_addr + control_offset,
				buf, control_size);
			if (ret)
				return ret;
		}
	}

	return 0;

}

static int rmi_f12_config(struct rmi_function *fn)
{
	struct rmi_driver *drv = fn->rmi_dev->driver;
	struct f12_data *f12 = dev_get_drvdata(&fn->dev);
	struct rmi_2d_sensor *sensor;
	int ret;

	sensor = &f12->sensor;

	if (!sensor->report_abs)
		drv->clear_irq_bits(fn->rmi_dev, f12->abs_mask);
	else
		drv->set_irq_bits(fn->rmi_dev, f12->abs_mask);

	drv->clear_irq_bits(fn->rmi_dev, f12->rel_mask);

	ret = rmi_f12_write_control_regs(fn);
	if (ret)
		dev_warn(&fn->dev,
			"Failed to write F12 control registers: %d\n", ret);

	if (f12->dt2w_supported) {
		mutex_lock(&f12->dt2w_lock);
		if (f12->gesture_active) {
			ret = rmi_f12_update_gesture_bit(f12, true);
			if (ret)
				dev_warn(&fn->dev,
					 "Failed to restore gesture mode: %d\n",
					 ret);
		}
		mutex_unlock(&f12->dt2w_lock);
	}

	return 0;
}

static int rmi_f12_probe(struct rmi_function *fn)
{
	struct f12_data *f12;
	int ret;
	struct rmi_device *rmi_dev = fn->rmi_dev;
	char buf;
	u16 query_addr = fn->fd.query_base_addr;
	const struct rmi_register_desc_item *item;
	struct rmi_2d_sensor *sensor;
	struct rmi_device_platform_data *pdata = rmi_get_platform_data(rmi_dev);
	struct rmi_driver_data *drvdata = dev_get_drvdata(&rmi_dev->dev);
	u16 data_offset = 0;
	int mask_size;

	rmi_dbg(RMI_DEBUG_FN, &fn->dev, "%s\n", __func__);

	mask_size = BITS_TO_LONGS(drvdata->irq_count) * sizeof(unsigned long);

	ret = rmi_read(fn->rmi_dev, query_addr, &buf);
	if (ret < 0) {
		dev_err(&fn->dev, "Failed to read general info register: %d\n",
			ret);
		return -ENODEV;
	}
	++query_addr;

	if (!(buf & BIT(0))) {
		dev_err(&fn->dev,
			"Behavior of F12 without register descriptors is undefined.\n");
		return -ENODEV;
	}

	f12 = devm_kzalloc(&fn->dev, sizeof(struct f12_data) + mask_size * 2,
			GFP_KERNEL);
	if (!f12)
		return -ENOMEM;

	f12->abs_mask = (unsigned long *)((char *)f12
			+ sizeof(struct f12_data));
	f12->rel_mask = (unsigned long *)((char *)f12
			+ sizeof(struct f12_data) + mask_size);

	set_bit(fn->irq_pos, f12->abs_mask);
	set_bit(fn->irq_pos + 1, f12->rel_mask);

	f12->has_dribble = !!(buf & BIT(3));

	if (fn->dev.of_node) {
		ret = rmi_2d_sensor_of_probe(&fn->dev, &f12->sensor_pdata);
		if (ret)
			return ret;
	} else {
		f12->sensor_pdata = pdata->sensor_pdata;
	}

	ret = rmi_read_register_desc(rmi_dev, query_addr,
					&f12->query_reg_desc);
	if (ret) {
		dev_err(&fn->dev,
			"Failed to read the Query Register Descriptor: %d\n",
			ret);
		return ret;
	}
	query_addr += 3;

	ret = rmi_read_register_desc(rmi_dev, query_addr,
						&f12->control_reg_desc);
	if (ret) {
		dev_err(&fn->dev,
			"Failed to read the Control Register Descriptor: %d\n",
			ret);
		return ret;
	}
	query_addr += 3;

	ret = rmi_read_register_desc(rmi_dev, query_addr,
						&f12->data_reg_desc);
	if (ret) {
		dev_err(&fn->dev,
			"Failed to read the Data Register Descriptor: %d\n",
			ret);
		return ret;
	}
	query_addr += 3;

	sensor = &f12->sensor;
	sensor->fn = fn;
	f12->data_addr = fn->fd.data_base_addr;
	sensor->pkt_size = rmi_register_desc_calc_size(&f12->data_reg_desc);

	sensor->axis_align =
		f12->sensor_pdata.axis_align;

	sensor->x_mm = f12->sensor_pdata.x_mm;
	sensor->y_mm = f12->sensor_pdata.y_mm;
	sensor->dribble = f12->sensor_pdata.dribble;

	if (sensor->sensor_type == rmi_sensor_default)
		sensor->sensor_type =
			f12->sensor_pdata.sensor_type;

	rmi_dbg(RMI_DEBUG_FN, &fn->dev, "%s: data packet size: %d\n", __func__,
		sensor->pkt_size);
	sensor->data_pkt = devm_kzalloc(&fn->dev, sensor->pkt_size, GFP_KERNEL);
	if (!sensor->data_pkt)
		return -ENOMEM;

	dev_set_drvdata(&fn->dev, f12);

	ret = rmi_f12_read_sensor_tuning(f12);
	if (ret)
		return ret;

	/*
	 * Figure out what data is contained in the data registers. HID devices
	 * may have registers defined, but their data is not reported in the
	 * HID attention report. Registers which are not reported in the HID
	 * attention report check to see if the device is receiving data from
	 * HID attention reports.
	 */
	item = rmi_get_register_desc_item(&f12->data_reg_desc, 0);
	if (item && !drvdata->attn_data.data)
		data_offset += item->reg_size;

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 1);
	if (item) {
		f12->data1 = item;
		f12->data1_offset = data_offset;
		data_offset += item->reg_size;
		sensor->nbr_fingers = item->num_subpackets;
		sensor->report_abs = 1;
		sensor->attn_size += item->reg_size;
	}

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 2);
	if (item && !drvdata->attn_data.data)
		data_offset += item->reg_size;

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 3);
	if (item && !drvdata->attn_data.data)
		data_offset += item->reg_size;

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 4);
	if (item && !drvdata->attn_data.data)
		data_offset += item->reg_size;

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 5);
	if (item) {
		f12->data5 = item;
		f12->data5_offset = data_offset;
		data_offset += item->reg_size;
		sensor->attn_size += item->reg_size;
	}

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 6);
	if (item && !drvdata->attn_data.data) {
		f12->data6 = item;
		f12->data6_offset = data_offset;
		data_offset += item->reg_size;
	}

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 7);
	if (item && !drvdata->attn_data.data)
		data_offset += item->reg_size;

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 8);
	if (item && !drvdata->attn_data.data)
		data_offset += item->reg_size;

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 9);
	if (item && !drvdata->attn_data.data) {
		f12->data9 = item;
		f12->data9_offset = data_offset;
		data_offset += item->reg_size;
		if (!sensor->report_abs)
			sensor->report_rel = 1;
	}

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 10);
	if (item && !drvdata->attn_data.data)
		data_offset += item->reg_size;

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 11);
	if (item && !drvdata->attn_data.data)
		data_offset += item->reg_size;

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 12);
	if (item && !drvdata->attn_data.data)
		data_offset += item->reg_size;

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 13);
	if (item && !drvdata->attn_data.data)
		data_offset += item->reg_size;

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 14);
	if (item && !drvdata->attn_data.data)
		data_offset += item->reg_size;

	item = rmi_get_register_desc_item(&f12->data_reg_desc, 15);
	if (item && !drvdata->attn_data.data) {
		f12->data15 = item;
		f12->data15_offset = data_offset;
		data_offset += item->reg_size;
	}

	/* allocate the in-kernel tracking buffers */
	sensor->tracking_pos = devm_kcalloc(&fn->dev,
			sensor->nbr_fingers, sizeof(struct input_mt_pos),
			GFP_KERNEL);
	sensor->tracking_slots = devm_kcalloc(&fn->dev,
			sensor->nbr_fingers, sizeof(int), GFP_KERNEL);
	sensor->objs = devm_kcalloc(&fn->dev,
			sensor->nbr_fingers,
			sizeof(struct rmi_2d_sensor_abs_object),
			GFP_KERNEL);
	if (!sensor->tracking_pos || !sensor->tracking_slots || !sensor->objs)
		return -ENOMEM;

	ret = rmi_2d_sensor_configure_input(fn, sensor);
	if (ret)
		return ret;

	ret = rmi_f12_dt2w_init(f12);
	if (ret)
		dev_warn(&fn->dev, "Double-tap wake not enabled: %d\n", ret);

	return 0;
}

static void rmi_f12_remove(struct rmi_function *fn)
{
	struct f12_data *f12 = dev_get_drvdata(&fn->dev);

	if (!f12)
		return;

	rmi_f12_dt2w_remove(f12);
}

struct rmi_function_handler rmi_f12_handler = {
	.driver = {
		.name = "rmi4_f12",
	},
	.func = 0x12,
	.probe = rmi_f12_probe,
	.remove = rmi_f12_remove,
	.config = rmi_f12_config,
	.attention = rmi_f12_attention,
};
