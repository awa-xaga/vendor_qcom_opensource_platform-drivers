// SPDX-License-Identifier: GPL-2.0-only
/*
 * Legacy SLIMbus client API compatibility for the Qualcomm audio stack.
 */
#include <linux/export.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <platform/linux/slimbus.h>
#include "slimbus.h"

struct slim_legacy_ele_access {
	u16 start_offset;
	u8 num_bytes;
	struct completion *comp;
};

static u16 slim_legacy_slicesize(int code)
{
	static const u8 sizetocode[16] = {
		0, 1, 2, 3, 3, 4, 4, 5, 5, 5, 5, 6, 6, 6, 6, 7
	};

	code = clamp(code, 1, (int)ARRAY_SIZE(sizetocode));

	return sizetocode[code - 1];
}

int slim_request_val_element(struct slim_device *sb,
			     struct slim_legacy_ele_access *msg,
			     u8 *buf, u8 len)
{
	struct slim_val_inf val;

	if (!sb || !sb->ctrl || !msg || !buf)
		return -EINVAL;

	val.start_offset = msg->start_offset;
	val.num_bytes = min_t(u8, msg->num_bytes, len);
	val.rbuf = buf;
	val.wbuf = NULL;
	val.comp = msg->comp;

	return slim_xfer_msg(sb, &val, SLIM_MSG_MC_REQUEST_VALUE);
}
EXPORT_SYMBOL_GPL(slim_request_val_element);

int slim_change_val_element(struct slim_device *sb,
			    struct slim_legacy_ele_access *msg,
			    const u8 *buf, u8 len)
{
	struct slim_val_inf val;

	if (!sb || !sb->ctrl || !msg || !buf)
		return -EINVAL;

	val.start_offset = msg->start_offset;
	val.num_bytes = min_t(u8, msg->num_bytes, len);
	val.rbuf = NULL;
	val.wbuf = buf;
	val.comp = msg->comp;

	return slim_xfer_msg(sb, &val, SLIM_MSG_MC_CHANGE_VALUE);
}
EXPORT_SYMBOL_GPL(slim_change_val_element);

int slim_user_msg(struct slim_device *sb, u8 la, u8 mt, u8 mc,
		  struct slim_legacy_ele_access *msg, u8 *buf, u8 len)
{
	struct slim_val_inf val;
	struct slim_msg_txn txn = {};
	u16 sl;

	if (!sb || !sb->ctrl || !msg || !buf || mt == SLIM_MSG_MT_CORE)
		return -EINVAL;

	sl = slim_legacy_slicesize(len);

	val.start_offset = msg->start_offset;
	val.num_bytes = len;
	val.rbuf = NULL;
	val.wbuf = buf;
	val.comp = msg->comp;

	txn.rl = len + 6;
	txn.mt = mt;
	txn.mc = mc;
	txn.dt = SLIM_MSG_DEST_LOGICALADDR;
	txn.la = la;
	txn.ec = ((sl | (1 << 3)) | ((msg->start_offset & 0xFFF) << 4));
	txn.msg = &val;
	txn.comp = msg->comp;

	return slim_do_transfer(sb->ctrl, &txn);
}
EXPORT_SYMBOL_GPL(slim_user_msg);

int slim_bulk_msg_write(struct slim_device *sb, u8 mt, u8 mc,
			struct slim_val_inf msgs[], int n,
			int (*comp_cb)(void *ctx, int err), void *ctx)
{
	int i, ret;

	if (!sb || !sb->ctrl || !msgs || n <= 0)
		return -EINVAL;

	for (i = 0; i < n; i++) {
		ret = slim_xfer_msg(sb, &msgs[i], mc);
		if (ret)
			return ret;
	}

	return 0;
}
EXPORT_SYMBOL_GPL(slim_bulk_msg_write);

int slim_reservemsg_bw(struct slim_device *sb, u32 bw_bps, bool commit)
{
	/* Bandwidth reservation is handled by the ADSP SLIMbus manager. */
	return 0;
}
EXPORT_SYMBOL_GPL(slim_reservemsg_bw);

MODULE_LICENSE("GPL v2");
