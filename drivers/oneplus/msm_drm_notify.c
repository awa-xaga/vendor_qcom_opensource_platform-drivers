// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2017, The Linux Foundation. All rights reserved.
 *
 * OnePlus MSM DRM display notification chain.
 *
 * Imported from the SDM845 4.19 OnePlus tree
 * (techpack/display/msm/msm_atomic.c, fd0476c96a3b).  The event values,
 * display ids and the blocking-notifier semantics are unchanged so the
 * fingerprint sensor drivers and the shipped OnePlus userspace keep their
 * kernel ABI.
 *
 * The 5.15 display driver lives in the separate vendor/qcom/opensource
 * display-drivers tree and is built as an out-of-tree module against this
 * tree's Module.symvers.  Keeping the chain here (instead of inside the
 * display module) lets both the display module and the in-tree fingerprint
 * modules link against one implementation.
 *
 * The display driver fires:
 *   MSM_DRM_EARLY_EVENT_BLANK / MSM_DRM_EVENT_BLANK  on panel blank/unblank
 *   MSM_DRM_ONSCREENFINGERPRINT_EVENT               when the FOD layer is
 *                                                   committed/removed
 * exactly where the 4.19 driver did.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/notifier.h>
#include <linux/msm_drm_notify.h>

static BLOCKING_NOTIFIER_HEAD(msm_drm_notifier_list);

/**
 * msm_drm_register_client - register a client notifier
 * @nb: notifier block to callback on events
 *
 * Register a notifier callback with the OnePlus display event chain.
 */
int msm_drm_register_client(struct notifier_block *nb)
{
	return blocking_notifier_chain_register(&msm_drm_notifier_list, nb);
}
EXPORT_SYMBOL(msm_drm_register_client);

/**
 * msm_drm_unregister_client - unregister a client notifier
 * @nb: notifier block to remove from the chain
 */
int msm_drm_unregister_client(struct notifier_block *nb)
{
	return blocking_notifier_chain_unregister(&msm_drm_notifier_list, nb);
}
EXPORT_SYMBOL(msm_drm_unregister_client);

/**
 * msm_drm_notifier_call_chain - notify clients of display events
 * @val: event (MSM_DRM_EARLY_EVENT_BLANK, MSM_DRM_EVENT_BLANK or
 *       MSM_DRM_ONSCREENFINGERPRINT_EVENT)
 * @v: struct msm_drm_notifier with the display id and a pointer to the
 *     blank/fingerprint value
 */
int msm_drm_notifier_call_chain(unsigned long val, void *v)
{
	return blocking_notifier_call_chain(&msm_drm_notifier_list, val, v);
}
EXPORT_SYMBOL(msm_drm_notifier_call_chain);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("OnePlus MSM DRM display event notification chain");
