// SPDX-License-Identifier: GPL-2.0-only
/*
 * /dev/ion userspace compatibility bridge over DMA-BUF Heaps for Qualcomm
 * Android 4.14 vendor blobs (qseecomd, keymaster@4.0, gatekeeper, gralloc,
 * hwcomposer, camera) running on Linux 5.10 CLO kernels.
 */

#define pr_fmt(fmt) "ion_compat: " fmt

#include <linux/compat.h>
#include <linux/dma-heap.h>
#include <linux/err.h>
#include <linux/fcntl.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/uaccess.h>
#include <uapi/linux/ion.h>
#include <uapi/linux/msm_ion_ids.h>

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

	heap = ion_compat_find_heap(data.heap_id_mask, data.flags);
	if (!heap) {
		pr_err_ratelimited("no dmabuf heap for mask=0x%x\n",
				   data.heap_id_mask);
		return -ENODEV;
	}

	fd = dma_heap_bufferfd_alloc(heap, data.len, O_RDWR | O_CLOEXEC, 0);
	dma_heap_put(heap);
	if (fd < 0)
		return fd;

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

static const struct file_operations ion_compat_fops = {
	.owner          = THIS_MODULE,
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

static int __init ion_compat_init(void)
{
	int ret = misc_register(&ion_compat_misc);

	if (ret)
		pr_err("failed to register /dev/ion compat miscdevice: %d\n", ret);
	else
		pr_info("registered /dev/ion compatibility bridge over DMA-BUF heaps\n");
	return ret;
}
late_initcall(ion_compat_init);
