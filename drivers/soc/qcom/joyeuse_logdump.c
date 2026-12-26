// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal bring-up aid for joyeuse/curtana (SM7125) on CLO 5.10.
 * Keeps a wakeup source active until system suspend is fixed.
 * (No logdump writes now that KernelSU v3.3.2 root is working.)
 */
#ifndef CONFIG_JOYEUSE_BOOT_DIAG

#define pr_fmt(fmt) "joyeuse_nosuspend: " fmt

#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/device.h>

static int __init joyeuse_nosuspend_init(void)
{
	struct wakeup_source *ws;

	ws = wakeup_source_register(NULL, "joyeuse_nosuspend");
	if (ws) {
		__pm_stay_awake(ws);
		pr_info("holding nosuspend wakelock\n");
	}
	return 0;
}
late_initcall_sync(joyeuse_nosuspend_init);

#endif /* !CONFIG_JOYEUSE_BOOT_DIAG */
