/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Linux 5.10 compatibility shim for Qualcomm msm_vidc (4.14 -> 5.10 port).
 * Copyright (c) 2026 KaKE-567 / IgnitionKernel
 */
#ifndef _MSM_VIDC_COMPAT_H_
#define _MSM_VIDC_COMPAT_H_

#include <linux/bitops.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/interconnect.h>
#include <linux/iommu.h>
#include <linux/math64.h>
#include <linux/slab.h>
#include <linux/types.h>
#include <linux/ion.h>

/* ---- 4.14 msm_media_info.h helper & multi-slice typo aliases ---- */
static inline unsigned int VENUS_EXTRADATA_SIZE(int width, int height)
{
	(void)height;
	(void)width;
	return 16 * 1024;
}

#ifndef V4L2_MPEG_VIDEO_MULTI_SICE_MODE_MAX_MB
#define V4L2_MPEG_VIDEO_MULTI_SICE_MODE_MAX_MB	V4L2_MPEG_VIDEO_MULTI_SLICE_MODE_MAX_MB
#endif
#ifndef V4L2_MPEG_VIDEO_MULTI_SICE_MODE_MAX_BYTES
#define V4L2_MPEG_VIDEO_MULTI_SICE_MODE_MAX_BYTES	V4L2_MPEG_VIDEO_MULTI_SLICE_MODE_MAX_BYTES
#endif

#ifndef SMEM_IMAGE_VERSION_TABLE
#define SMEM_IMAGE_VERSION_TABLE	469
#endif

/* ---- coresight-stm log helper stub ---- */
static inline int stm_log_inv_ts(u32 m, u32 c, const void *data, size_t size)
{
	(void)m;
	(void)c;
	(void)data;
	return (int)size;
}

/* ---- ION heap IDs & content-protection flags from 4.14 msm_ion.h ---- */
#ifndef ION_HEAP
#define ION_HEAP(bit)			BIT(bit)
#endif
#ifndef ION_CP_MM_HEAP_ID
#define ION_CP_MM_HEAP_ID		8
#endif
#ifndef ION_SECURE_HEAP_ID
#define ION_SECURE_HEAP_ID		9
#endif
#ifndef ION_ADSP_HEAP_ID
#define ION_ADSP_HEAP_ID		22
#endif
#ifndef ION_SYSTEM_HEAP_ID
#define ION_SYSTEM_HEAP_ID		25
#endif
#ifndef ION_FLAG_CP_BITSTREAM
#define ION_FLAG_CP_BITSTREAM		BIT(18)
#endif
#ifndef ION_FLAG_CP_PIXEL
#define ION_FLAG_CP_PIXEL		BIT(19)
#endif
#ifndef ION_FLAG_CP_NON_PIXEL
#define ION_FLAG_CP_NON_PIXEL		BIT(20)
#endif
#ifndef ION_FLAG_SECURE
#define ION_FLAG_SECURE			BIT(31)
#endif

/* ---- 4.14 arm/dma-iommu wrapper replaced by standard iommu_domain ---- */
struct dma_iommu_mapping {
	struct iommu_domain *domain;
};

/* ---- 4.14 msm-bus replaced by 5.10 interconnect API (graceful no-op if absent) ---- */
struct msm_bus_client_handle {
	struct icc_path *path;
};

static inline struct msm_bus_client_handle *
msm_bus_scale_register_dev(struct device *dev, u32 master, u32 slave,
			   const char *name, bool active_only)
{
	struct msm_bus_client_handle *h;
	struct icc_path *path = NULL;

	(void)master;
	(void)slave;
	(void)name;
	(void)active_only;

	h = kzalloc(sizeof(*h), GFP_KERNEL);
	if (!h)
		return ERR_PTR(-ENOMEM);

	if (dev && dev->of_node) {
		path = of_icc_get_by_index(dev, 0);
		if (IS_ERR_OR_NULL(path))
			path = NULL;
	}
	h->path = path;
	return h;
}

static inline struct msm_bus_client_handle *
msm_bus_scale_register(u32 master, u32 slave, const char *name, bool active_only)
{
	return msm_bus_scale_register_dev(NULL, master, slave, name, active_only);
}

static inline int msm_bus_scale_update_bw(struct msm_bus_client_handle *h,
					  u64 ab, u64 ib)
{
	u32 avg_kbps, peak_kbps;

	if (!h || !h->path)
		return 0;

	/* Convert Bps to kBps for Linux interconnect framework */
	avg_kbps = (u32)div_u64(ab, 1000);
	peak_kbps = (u32)div_u64(ib, 1000);
	return icc_set_bw(h->path, avg_kbps, peak_kbps);
}

static inline void msm_bus_scale_unregister(struct msm_bus_client_handle *h)
{
	if (!h)
		return;
	if (h->path)
		icc_put(h->path);
	kfree(h);
}

/* ---- cx_ipeak no-ops (unused on atoll) ---- */
struct cx_ipeak_client;

static inline struct cx_ipeak_client *cx_ipeak_register(struct device_node *np,
							const char *name)
{
	(void)np;
	(void)name;
	return NULL;
}

static inline void cx_ipeak_unregister(struct cx_ipeak_client *client)
{
	(void)client;
}

static inline int cx_ipeak_update(struct cx_ipeak_client *client, bool up)
{
	(void)client;
	(void)up;
	return 0;
}

/* ---- fastcvpd no-ops (unused on atoll) ---- */
static inline int fastcvpd_video_send_cmd_hfi_queue(phys_addr_t *paddr,
						    u32 size)
{
	(void)paddr;
	(void)size;
	return 0;
}

static inline int fastcvpd_video_suspend(u32 flags)
{
	(void)flags;
	return 0;
}

static inline int fastcvpd_video_resume(u32 flags)
{
	(void)flags;
	return 0;
}

static inline int fastcvpd_video_shutdown(u32 flags)
{
	(void)flags;
	return 0;
}

/* ---- Zero-cost trace stubs (matching msm_vidc_events.h signatures) ---- */
static inline void trace_msm_v4l2_vidc_open_start(char *dummy) {}
static inline void trace_msm_v4l2_vidc_open_end(char *dummy) {}
static inline void trace_msm_v4l2_vidc_close_start(char *dummy) {}
static inline void trace_msm_v4l2_vidc_close_end(char *dummy) {}
static inline void trace_msm_v4l2_vidc_fw_load_start(char *dummy) {}
static inline void trace_msm_v4l2_vidc_fw_load_end(char *dummy) {}
static inline void trace_msm_vidc_common_state_change(void *instp,
						      int old_state,
						      int new_state) {}
static inline void trace_venus_hfi_var_done(u32 cp_start, u32 cp_size,
					    u32 cp_nonpixel_start,
					    u32 cp_nonpixel_size) {}
static inline void trace_msm_v4l2_vidc_buffer_event_start(char *event_type,
							  u32 device_addr,
							  int64_t timestamp,
							  u32 alloc_len,
							  u32 filled_len,
							  u32 offset) {}
static inline void trace_msm_v4l2_vidc_buffer_event_end(char *event_type,
							u32 device_addr,
							int64_t timestamp,
							u32 alloc_len,
							u32 filled_len,
							u32 offset) {}
static inline void trace_msm_smem_buffer_dma_op_start(char *buffer_op,
						      u32 buffer_type,
						      unsigned int heap_mask,
						      size_t size,
						      u32 align,
						      u32 flags,
						      int map_kernel) {}
static inline void trace_msm_smem_buffer_dma_op_end(char *buffer_op,
						    u32 buffer_type,
						    unsigned int heap_mask,
						    size_t size,
						    u32 align,
						    u32 flags,
						    int map_kernel) {}
static inline void trace_msm_smem_buffer_iommu_op_start(char *buffer_op,
							int domain_num,
							int partition_num,
							unsigned long align,
							unsigned long iova,
							unsigned long buffer_size) {}
static inline void trace_msm_smem_buffer_iommu_op_end(char *buffer_op,
						      int domain_num,
						      int partition_num,
						      unsigned long align,
						      unsigned long iova,
						      unsigned long buffer_size) {}
static inline void trace_msm_vidc_perf_clock_scale(const char *clock_name,
						   unsigned long frequency) {}
static inline void trace_msm_vidc_perf_bus_vote(const char *governor_mode,
						unsigned long ab) {}

#endif /* _MSM_VIDC_COMPAT_H_ */
