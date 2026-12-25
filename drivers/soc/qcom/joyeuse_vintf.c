// SPDX-License-Identifier: GPL-2.0-only
/*
 * joyeuse: hide the hardware video codec service from Android
 *
 * The vendor image declares android.hardware.media.c2@1.0::IComponentStore/default
 * in its VINTF manifest. That service needs /dev/video32 and /dev/video33
 * (msm_vidc), which this kernel does not have yet: it crashes for every client.
 * mediaserver asks it for ever, StorageManagerService waits for mediaserver and
 * the internal storage is never mounted.
 *
 * Android does not wait for a service that is not declared and uses the software
 * codecs. So blank out that single line in the page cache copy of the manifest.
 * The partition itself is read only and is not changed. The page stays
 * referenced, it can not be dropped and read again.
 *
 * Remove this when msm_vidc is ported.
 */
#define pr_fmt(fmt) "joyeuse_vintf: " fmt

#include <linux/delay.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/fs_struct.h>
#include <linux/highmem.h>
#include <linux/init.h>
#include <linux/init_task.h>
#include <linux/kthread.h>
#include <linux/pagemap.h>
#include <linux/string.h>

#define MANIFEST	"/vendor/etc/vintf/manifest.xml"
#define INTERFACE	"<fqname>@1.0::IComponentStore/default</fqname>"

static struct file *vintf_open(void)
{
	struct path root;
	struct file *file;

	/* the root of init, as for the firmware files */
	task_lock(&init_task);
	get_fs_root(init_task.fs, &root);
	task_unlock(&init_task);

	file = file_open_root(root.dentry, root.mnt, MANIFEST, O_RDONLY, 0);
	path_put(&root);
	return file;
}

static int vintf_hide(struct file *file)
{
	struct address_space *mapping = file->f_mapping;
	loff_t size = i_size_read(file_inode(file));
	pgoff_t index;

	for (index = 0; (loff_t)index << PAGE_SHIFT < size; index++) {
		struct page *page = read_mapping_page(mapping, index, NULL);
		char *addr, *found;
		size_t len;

		if (IS_ERR(page))
			return PTR_ERR(page);

		len = min_t(loff_t, size - ((loff_t)index << PAGE_SHIFT), PAGE_SIZE);
		lock_page(page);
		addr = kmap(page);
		found = strnstr(addr, INTERFACE, len);
		if (found)
			memset(found, ' ', strlen(INTERFACE));
		flush_dcache_page(page);
		kunmap(page);
		unlock_page(page);
		if (found)
			return 0;	/* keeps the reference on purpose */
		put_page(page);
	}
	return -ENOENT;
}

static int vintf_thread(void *unused)
{
	struct file *file;
	int i, ret;

	/* /vendor is there about 2 s after the start, its readers come later */
	for (i = 0; i < 12000; i++) {
		file = vintf_open();
		if (!IS_ERR(file)) {
			ret = vintf_hide(file);
			fput(file);
			pr_info("hardware video codecs hidden from Android: %d\n", ret);
			return 0;
		}
		msleep(10);
	}
	pr_err("no %s: %ld\n", MANIFEST, PTR_ERR(file));
	return 0;
}

static int __init joyeuse_vintf_init(void)
{
	struct task_struct *t = kthread_run(vintf_thread, NULL, "joyeuse_vintf");

	return PTR_ERR_OR_ZERO(t);
}
late_initcall(joyeuse_vintf_init);
