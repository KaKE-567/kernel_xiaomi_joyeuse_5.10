// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal bring-up aid for joyeuse/curtana (SM7125) on CLO 5.10.
 *
 * Keeps a wakeup source active until system suspend is fixed (same as
 * upstream joyeuse_boot_diag's jdiag wakelock). The previous 500ms
 * REQ_PREFLUSH|REQ_FUA logdump flush thread has been removed because it
 * stalled UFS I/O for browsers and audio playback.
 */
#ifndef CONFIG_JOYEUSE_BOOT_DIAG

#define pr_fmt(fmt) "joyeuse_nosuspend: " fmt

#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/pm_wakeup.h>

static int __init joyeuse_nosuspend_init(void)
{
	struct wakeup_source *ws;

	ws = wakeup_source_register(NULL, "joyeuse_nosuspend");
	if (ws) {
		__pm_stay_awake(ws);
		pr_info("holding nosuspend wakelock (logdump FUA thread disabled)\n");
	}
	return 0;
}
late_initcall_sync(joyeuse_nosuspend_init);

#endif /* !CONFIG_JOYEUSE_BOOT_DIAG */
