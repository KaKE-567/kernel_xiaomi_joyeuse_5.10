// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal bring-up aid for joyeuse/curtana (SM7125) on CLO 5.10:
 *  1. Hold a permanent wakeup source until system suspend is fixed
 *     (matches upstream joyeuse_boot_diag's jdiag wakelock).
 *  2. Stream kernel dmesg continuously to PARTLABEL=logdump using the
 *     JDIAGLOG slot format so recovery (AnyKernel3 save_boot_log) saves
 *     the exact Wi-Fi / GPU / panic log to /sdcard/Documents/joyeuse-log
 *     without needing root, Magisk, or a PC.
 *
 * No perf counters, no benchmark threads, no intentional panics.
 */
#ifndef CONFIG_JOYEUSE_BOOT_DIAG

#define pr_fmt(fmt) "jlogdump: " fmt

#include <linux/bio.h>
#include <linux/blkdev.h>
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/kmsg_dump.h>
#include <linux/kthread.h>
#include <linux/mm.h>
#include <linux/mount.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/pm_wakeup.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/utsname.h>
#include <linux/vmalloc.h>

#define JD_DISK		"PARTLABEL=logdump"
#define JD_SLOTS	16
#define JD_SLOT_SIZE	SZ_4M
#define JD_LOG_MAX	(JD_SLOT_SIZE - PAGE_SIZE)
#define JD_MAGIC	"JDIAGLOG "

static struct block_device *jl_bdev;
static char *jl_log, *jl_page;
static size_t jl_len, jl_done;
static loff_t jl_slot;
static u32 jl_seq;
static DEFINE_MUTEX(jl_lock);

static int jl_io(int op, loff_t pos, void *buf, size_t len)
{
	while (len) {
		struct bio *bio = bio_alloc(GFP_KERNEL, 32);
		int i, n = min_t(size_t, DIV_ROUND_UP(len, PAGE_SIZE), 32), ret;

		if (!bio)
			return -ENOMEM;
		bio_set_dev(bio, jl_bdev);
		bio->bi_iter.bi_sector = pos >> SECTOR_SHIFT;
		bio->bi_opf = op;
		for (i = 0; i < n; i++)
			__bio_add_page(bio, vmalloc_to_page(buf + i * PAGE_SIZE),
				       PAGE_SIZE, 0);
		ret = submit_bio_wait(bio);
		bio_put(bio);
		if (ret)
			return ret;
		pos += n * PAGE_SIZE;
		buf += n * PAGE_SIZE;
		len -= min_t(size_t, len, n * PAGE_SIZE);
	}
	return 0;
}

static int jl_open(void)
{
	dev_t dev = name_to_dev_t(JD_DISK);
	u32 seq, best = 0;
	int i, slot = 0, ret;
	loff_t pos;

	if (!dev)
		return 0;
	jl_bdev = blkdev_get_by_dev(dev, FMODE_READ | FMODE_WRITE, NULL);
	if (IS_ERR(jl_bdev))
		return PTR_ERR(jl_bdev);
	if (i_size_read(jl_bdev->bd_inode) < (loff_t)JD_SLOTS * JD_SLOT_SIZE)
		return -ENOSPC;

	for (i = 0; i < JD_SLOTS; i++) {
		ret = jl_io(REQ_OP_READ, (loff_t)i * JD_SLOT_SIZE,
			    jl_page, PAGE_SIZE);
		if (ret)
			return ret;
		if (!memchr_inv(jl_page, 0, PAGE_SIZE))
			continue;
		if (strncmp(jl_page, JD_MAGIC, strlen(JD_MAGIC)) ||
		    sscanf(jl_page + strlen(JD_MAGIC), "seq=%u", &seq) != 1)
			return -EEXIST;
		if (seq > best) {
			best = seq;
			slot = (i + 1) % JD_SLOTS;
		}
	}

	if (!best) {
		size_t chunk = 32 * PAGE_SIZE;
		void *buf = vmalloc(chunk);

		if (!buf)
			return -ENOMEM;
		for (pos = 0; pos < (loff_t)JD_SLOTS * JD_SLOT_SIZE; pos += chunk) {
			ret = jl_io(REQ_OP_READ, pos, buf, chunk);
			if (!ret && memchr_inv(buf, 0, chunk))
				ret = -EEXIST;
			if (ret)
				break;
		}
		vfree(buf);
		if (ret)
			return ret;
	}
	jl_slot = (loff_t)slot * JD_SLOT_SIZE;
	jl_seq = best + 1;
	return 1;
}

static void jl_flush(void)
{
	static struct kmsg_dumper iter = { .active = true };
	static char line[2048];
	static int state;
	size_t len, from;
	int ret;

	if (!jl_log || !jl_page)
		return;
	mutex_lock(&jl_lock);
	while (kmsg_dump_get_line(&iter, true, line, sizeof(line), &len)) {
		if (jl_len >= JD_LOG_MAX)
			break;
		len = min_t(size_t, len, JD_LOG_MAX - jl_len);
		memcpy(jl_log + jl_len, line, len);
		jl_len += len;
	}

	if (!state) {
		state = jl_open();
		if (state)
			pr_info("logdump: %s (%d) slot %lld seq %u\n",
				state > 0 ? "active" : "disabled", state,
				jl_slot / JD_SLOT_SIZE, jl_seq);
	}
	if (state > 0 && jl_done != jl_len) {
		from = round_down(jl_done, PAGE_SIZE);
		ret = jl_io(REQ_OP_WRITE | REQ_SYNC,
			    jl_slot + PAGE_SIZE + from,
			    jl_log + from, jl_len - from);
		if (!ret) {
			memset(jl_page, 0, PAGE_SIZE);
			scnprintf(jl_page, PAGE_SIZE,
				  JD_MAGIC "seq=%u len=%zu build=%s\n",
				  jl_seq, jl_len, init_utsname()->version);
			ret = jl_io(REQ_OP_WRITE | REQ_SYNC | REQ_PREFLUSH |
				    REQ_FUA, jl_slot, jl_page, PAGE_SIZE);
		}
		if (ret)
			state = ret;
		else
			jl_done = jl_len;
	}
	mutex_unlock(&jl_lock);
}

static int jl_thread(void *unused)
{
	for (;;) {
		jl_flush();
		msleep(500);
	}
	return 0;
}

static int __init jl_init(void)
{
	struct wakeup_source *ws;
	struct task_struct *t;

	/* Suspend is not working yet on SM7125 5.10; keep system awake */
	ws = wakeup_source_register(NULL, "joyeuse_nosuspend");
	if (ws)
		__pm_stay_awake(ws);

	jl_log = vzalloc(JD_LOG_MAX);
	jl_page = vzalloc(PAGE_SIZE);
	if (!jl_log || !jl_page)
		return 0;

	t = kthread_run(jl_thread, NULL, "jlogdump");
	if (IS_ERR(t))
		pr_warn("failed to start jlogdump thread: %ld\n", PTR_ERR(t));
	else
		pr_info("nosuspend wakelock + logdump writer started\n");
	return 0;
}
late_initcall_sync(jl_init);

#endif /* !CONFIG_JOYEUSE_BOOT_DIAG */
