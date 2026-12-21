// SPDX-License-Identifier: GPL-2.0-only
/*
 * /dev/ion userspace compatibility bridge over DMA-BUF Heaps for Qualcomm
 * Android 4.14 vendor blobs (qseecomd, keymaster@4.0, gatekeeper, gralloc,
 * hwcomposer, camera) running on Linux 5.10 CLO kernels.
 */

#define pr_fmt(fmt) "ion_compat: " fmt

#include <linux/compat.h>
#include <linux/cpufreq.h>
#include <linux/dma-heap.h>
#include <linux/err.h>
#include <linux/fcntl.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/sched/debug.h>
#include <linux/sched/signal.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <uapi/linux/ion.h>
#include <uapi/linux/msm_ion_ids.h>

extern void qseecom_diag_dump(void);

static atomic_t ion_diag_opens = ATOMIC_INIT(0);
static atomic_t ion_diag_allocs = ATOMIC_INIT(0);
static atomic_t ion_diag_errs = ATOMIC_INIT(0);
static u32 ion_diag_last_mask;
static int ion_diag_last_err;
static struct delayed_work boot_diag_work;
static int boot_diag_rounds;

#define ION_ABI_VERSION_2 2

struct ion_compat_heap_desc {
	const char *ion_name;
	u32 ion_type;
	u32 ion_id;
	const char *dmabuf_heap;
	const char *fallback_heap;
};

static const struct ion_compat_heap_desc ion_heaps[] = {
	/* Stock SM7125 4.14 ION heap IDs (from live /soc/qcom,ion DT) */
	{ "qseecom",    ION_HEAP_TYPE_DMA,    27, "qcom,qseecom",    "qcom,qseecom-ta" },
	{ "qseecom_ta", ION_HEAP_TYPE_DMA,    19, "qcom,qseecom-ta", "qcom,qseecom" },
	{ "system",     ION_HEAP_TYPE_SYSTEM, 25, "qcom,system",     "system" },
	{ "adsp",       ION_HEAP_TYPE_DMA,    22, "qcom,adsp",       "qcom,qseecom" },
	{ "audio",      ION_HEAP_TYPE_DMA,    28, "qcom,adsp",       "qcom,qseecom" },
	{ "secure_disp", ION_HEAP_TYPE_DMA,   10, "qcom,adsp",       "qcom,system" },
	{ "cp_mm",      ION_HEAP_TYPE_SYSTEM, 9,  "qcom,system",     "system" },
	/* Qualcomm 5.10 msm_ion_ids.h heap IDs */
	{ "system",     ION_HEAP_TYPE_SYSTEM, 0,  "qcom,system",     "system" },
	{ "qseecom",    ION_HEAP_TYPE_DMA,    7,  "qcom,qseecom",    "qcom,qseecom-ta" },
	{ "qseecom_ta", ION_HEAP_TYPE_DMA,    1,  "qcom,qseecom-ta", "qcom,qseecom" },
	{ "adsp",       ION_HEAP_TYPE_DMA,    4,  "qcom,adsp",       "qcom,qseecom" },
	{ "audio",      ION_HEAP_TYPE_DMA,    8,  "qcom,adsp",       "qcom,qseecom" },
	{ "camera",     ION_HEAP_TYPE_SYSTEM, 2,  "qcom,system",     "system" },
	{ "display",    ION_HEAP_TYPE_SYSTEM, 3,  "qcom,system",     "system" },
};

static struct dma_heap *ion_compat_find_heap(u32 heap_id_mask, u32 flags)
{
	struct dma_heap *heap = NULL;
	bool uncached = !(flags & ION_FLAG_CACHED);
	size_t i;

	for (i = 0; i < ARRAY_SIZE(ion_heaps); i++) {
		if (!(heap_id_mask & (1U << ion_heaps[i].ion_id)))
			continue;
		if (uncached && ion_heaps[i].ion_type == ION_HEAP_TYPE_SYSTEM) {
			heap = dma_heap_find("qcom,system-uncached");
			if (heap)
				return heap;
		}
		heap = dma_heap_find(ion_heaps[i].dmabuf_heap);
		if (heap)
			return heap;
		if (ion_heaps[i].fallback_heap) {
			heap = dma_heap_find(ion_heaps[i].fallback_heap);
			if (heap)
				return heap;
		}
	}

	/* Fallback for any other MSM heap mask to system heap */
	if (uncached) {
		heap = dma_heap_find("qcom,system-uncached");
		if (heap)
			return heap;
	}
	heap = dma_heap_find("qcom,system");
	if (heap)
		return heap;
	return dma_heap_find("system");
}

static long ion_compat_alloc(struct ion_allocation_data __user *arg)
{
	struct ion_allocation_data data;
	struct dma_heap *heap;
	int fd;

	if (copy_from_user(&data, arg, sizeof(data)))
		return -EFAULT;

	if (!data.len)
		return -EINVAL;

	atomic_inc(&ion_diag_allocs);
	ion_diag_last_mask = data.heap_id_mask;

	heap = ion_compat_find_heap(data.heap_id_mask, data.flags);
	if (!heap) {
		atomic_inc(&ion_diag_errs);
		ion_diag_last_err = -ENODEV;
		pr_err_ratelimited("no dmabuf heap for mask=0x%x\n",
				   data.heap_id_mask);
		return -ENODEV;
	}

	fd = dma_heap_bufferfd_alloc(heap, data.len, O_RDWR | O_CLOEXEC, 0);
	dma_heap_put(heap);
	if (fd < 0) {
		atomic_inc(&ion_diag_errs);
		ion_diag_last_err = fd;
		return fd;
	}

	data.fd = fd;
	if (copy_to_user(arg, &data, sizeof(data)))
		return -EFAULT;

	return 0;
}

static long ion_compat_heap_query(struct ion_heap_query __user *arg)
{
	struct ion_heap_query query;
	struct ion_heap_data __user *ubuf;
	struct ion_heap_data hdata;
	u32 cnt = ARRAY_SIZE(ion_heaps);
	u32 to_copy, i;

	if (copy_from_user(&query, arg, sizeof(query)))
		return -EFAULT;

	if (!query.heaps) {
		query.cnt = cnt;
		if (copy_to_user(arg, &query, sizeof(query)))
			return -EFAULT;
		return 0;
	}

	to_copy = min(query.cnt, cnt);
	ubuf = u64_to_user_ptr(query.heaps);
	for (i = 0; i < to_copy; i++) {
		memset(&hdata, 0, sizeof(hdata));
		strscpy(hdata.name, ion_heaps[i].ion_name, sizeof(hdata.name));
		hdata.type = ion_heaps[i].ion_type;
		hdata.heap_id = ion_heaps[i].ion_id;
		if (copy_to_user(&ubuf[i], &hdata, sizeof(hdata)))
			return -EFAULT;
	}

	query.cnt = to_copy;
	if (copy_to_user(arg, &query, sizeof(query)))
		return -EFAULT;

	return 0;
}

static long ion_compat_ioctl(struct file *filp, unsigned int cmd,
			     unsigned long arg)
{
	switch (cmd) {
	case ION_IOC_ALLOC:
		return ion_compat_alloc((void __user *)arg);
	case ION_IOC_HEAP_QUERY:
		return ion_compat_heap_query((void __user *)arg);
	case ION_IOC_ABI_VERSION: {
		u32 ver = ION_ABI_VERSION_2;

		if (copy_to_user((void __user *)arg, &ver, sizeof(ver)))
			return -EFAULT;
		return 0;
	}
	default:
		return -ENOTTY;
	}
}

static int ion_compat_open(struct inode *inode, struct file *filp)
{
	atomic_inc(&ion_diag_opens);
	return 0;
}

static const struct file_operations ion_compat_fops = {
	.owner          = THIS_MODULE,
	.open           = ion_compat_open,
	.unlocked_ioctl = ion_compat_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl   = ion_compat_ioctl,
#endif
};

static struct miscdevice ion_compat_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name  = "ion",
	.fops  = &ion_compat_fops,
};

static bool diag_heap_exists(const char *name)
{
	struct dma_heap *h = dma_heap_find(name);

	if (!h)
		return false;
	dma_heap_put(h);
	return true;
}

static void boot_diag_fn(struct work_struct *work)
{
	struct task_struct *p;
	struct task_struct *init_task_p = NULL;
	struct task_struct *km_task_p = NULL;
	struct task_struct *qs_task_p = NULL;
	struct task_struct *sf_task_p = NULL;
	struct task_struct *comp_task_p = NULL;
	bool has_system_server = false;

	pr_emerg("=== BOOT_DIAG #%d ===\n", ++boot_diag_rounds);
	pr_emerg("DIAG_CPUFREQ: cpu0=%u kHz cpu6=%u kHz\n",
		 cpufreq_quick_get(0), cpufreq_quick_get(6));
	qseecom_diag_dump();
	pr_emerg("DIAG_ION: opens=%d allocs=%d errs=%d last_mask=0x%x last_err=%d heaps[qsee=%d ta=%d sys=%d unc=%d]\n",
		 atomic_read(&ion_diag_opens),
		 atomic_read(&ion_diag_allocs),
		 atomic_read(&ion_diag_errs),
		 ion_diag_last_mask,
		 ion_diag_last_err,
		 diag_heap_exists("qcom,qseecom"),
		 diag_heap_exists("qcom,qseecom-ta"),
		 diag_heap_exists("qcom,system"),
		 diag_heap_exists("qcom,system-uncached"));

	rcu_read_lock();
	for_each_process(p) {
		if (p->pid == 1)
			init_task_p = p;
		if (strstr(p->comm, "keymaster"))
			km_task_p = p;
		if (strstr(p->comm, "qseecom"))
			qs_task_p = p;
		if (strstr(p->comm, "surfaceflinger"))
			sf_task_p = p;
		if (strstr(p->comm, "composer"))
			comp_task_p = p;
		if (strstr(p->comm, "system_server"))
			has_system_server = true;
		if (p->pid == 1 ||
		    strstr(p->comm, "vold") ||
		    strstr(p->comm, "keymaster") ||
		    strstr(p->comm, "keystore") ||
		    strstr(p->comm, "qseecom") ||
		    strstr(p->comm, "vdc") ||
		    strstr(p->comm, "surfaceflinger") ||
		    strstr(p->comm, "composer") ||
		    strstr(p->comm, "bootanim") ||
		    strstr(p->comm, "system_server") ||
		    strstr(p->comm, "zygote")) {
			pr_emerg("DIAG_PROC: pid=%d state=%ld comm=%s\n",
				 p->pid, p->state, p->comm);
		}
	}
	if (init_task_p) {
		pr_emerg("DIAG_STACK pid=1 (init):\n");
		show_stack(init_task_p, NULL, KERN_EMERG);
	}
	if (km_task_p) {
		pr_emerg("DIAG_STACK pid=%d (%s):\n", km_task_p->pid, km_task_p->comm);
		show_stack(km_task_p, NULL, KERN_EMERG);
	}
	if (qs_task_p) {
		pr_emerg("DIAG_STACK pid=%d (%s):\n", qs_task_p->pid, qs_task_p->comm);
		show_stack(qs_task_p, NULL, KERN_EMERG);
	}
	if (sf_task_p) {
		pr_emerg("DIAG_STACK pid=%d (%s):\n", sf_task_p->pid, sf_task_p->comm);
		show_stack(sf_task_p, NULL, KERN_EMERG);
	}
	if (comp_task_p) {
		pr_emerg("DIAG_STACK pid=%d (%s):\n", comp_task_p->pid, comp_task_p->comm);
		show_stack(comp_task_p, NULL, KERN_EMERG);
	}
	rcu_read_unlock();

	if (has_system_server) {
		pr_emerg("DIAG: system_server is ALIVE, disabling auto-ramoops panic\n");
		return;
	}

	if (boot_diag_rounds < 5) {
		schedule_delayed_work(&boot_diag_work, msecs_to_jiffies(70000));
	} else {
		pr_emerg("DIAG: no system_server by ~320s, triggering warm-reboot panic to preserve console-ramoops-0!\n");
		panic("BOOT_DIAG_320S_NO_SYSTEM_SERVER");
	}
}

static int __init ion_compat_init(void)
{
	int ret = misc_register(&ion_compat_misc);

	if (ret)
		pr_err("failed to register /dev/ion compat miscdevice: %d\n", ret);
	else
		pr_info("registered /dev/ion compatibility bridge over DMA-BUF heaps\n");
	INIT_DELAYED_WORK(&boot_diag_work, boot_diag_fn);
	schedule_delayed_work(&boot_diag_work, msecs_to_jiffies(40000));
	return ret;
}
late_initcall(ion_compat_init);
