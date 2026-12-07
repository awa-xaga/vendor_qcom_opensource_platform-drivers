/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2017, The Linux Foundation. All rights reserved.
 *
 * OnePlus MSM DRM display notification chain.
 *
 * Imported from the SDM845 4.19 OnePlus tree
 * (include/linux/msm_drm_notify.h, fd0476c96a3b).  The event and display-id
 * values are unchanged so the OnePlus fingerprint and charger userspace
 * keep their kernel ABI.  The 5.15 display driver re-implements the
 * blocking notifier chain (msm_atomic.c) and fires the same events it
 * already emits through panel_event_notifier().
 */
#ifndef _MSM_DRM_NOTIFY_H_
#define _MSM_DRM_NOTIFY_H_

#include <linux/notifier.h>

/* A hardware display blank change occurred */
#define MSM_DRM_EVENT_BLANK			0x01
/* A hardware display blank early change occurred */
#define MSM_DRM_EARLY_EVENT_BLANK		0x02

enum {
	/* panel: power on */
	MSM_DRM_BLANK_UNBLANK,
	/* panel: power off */
	MSM_DRM_BLANK_POWERDOWN,
	/* panel: power on for tp*/
	MSM_DRM_BLANK_UNBLANK_CUST,
	/* panel: lcd doze mode */
	MSM_DRM_BLANK_NORMAL,
	/* panel: power off */
	MSM_DRM_BLANK_POWERDOWN_CUST,
	/* panel: fingerprit on display */
	MSM_DRM_ONSCREENFINGERPRINT_EVENT,
};

enum msm_drm_display_id {
	/* primary display */
	MSM_DRM_PRIMARY_DISPLAY,
	/* external display */
	MSM_DRM_EXTERNAL_DISPLAY,
	MSM_DRM_DISPLAY_MAX
};

struct msm_drm_notifier {
	enum msm_drm_display_id id;
	void *data;
};

int msm_drm_register_client(struct notifier_block *nb);
int msm_drm_unregister_client(struct notifier_block *nb);
int msm_drm_notifier_call_chain(unsigned long val, void *v);

#endif /* _MSM_DRM_NOTIFY_H_ */
