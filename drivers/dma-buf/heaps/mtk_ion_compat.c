// SPDX-License-Identifier: GPL-2.0
/*
 * Legacy MediaTek ION interface on top of DMA-BUF heaps
 *
 * The vendor user space of devices that shipped with a 4.19 kernel (gralloc,
 * libion_mtk and their users) talks to /dev/ion with the handle based ION
 * ABI of the MediaTek 4.19 kernels, and its ION_IOC_CUSTOM extensions.
 * Kernels from 5.10 on only have DMA-BUF heaps. This driver provides that
 * ABI and allocates every buffer from the matching DMA-BUF heap, so the
 * buffers are plain dma-bufs that the display, GPU and other drivers import
 * as usual.
 */

#define pr_fmt(fmt) "ion_compat: " fmt

#include <linux/compat.h>
#include <linux/dma-buf.h>
#include <linux/dma-direction.h>
#include <linux/dma-heap.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/idr.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/scatterlist.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "mtk_ion_compat.h"

/* ABI of the MediaTek 4.19 drivers/staging/android/uapi/mtk_ion/ion.h */

#define ION_FLAG_CACHED			1

#define ION_HEAP_TYPE_SYSTEM		0
#define ION_HEAP_TYPE_SYSTEM_CONTIG	1
#define ION_HEAP_TYPE_MULTIMEDIA	10
#define ION_HEAP_TYPE_FB		11
#define ION_HEAP_TYPE_MM_FOR_CAMERA	12

struct ion_allocation_data {
	__u64 len;
	__u64 align;
	__u32 heap_id_mask;
	__u32 flags;
	__s32 handle;
};

struct ion_fd_data {
	__s32 handle;
	__s32 fd;
};

struct ion_handle_data {
	__s32 handle;
};

struct ion_custom_data {
	__u32 cmd;
	__u64 arg;
};

#define MAX_HEAP_NAME			32

struct ion_heap_data {
	char name[MAX_HEAP_NAME];
	__u32 type;
	__u32 heap_id;
	__u32 reserved0;
	__u32 reserved1;
	__u32 reserved2;
};

struct ion_heap_query {
	__u32 cnt;
	__u32 reserved0;
	__u64 heaps;
	__u32 reserved1;
	__u32 reserved2;
};

#define ION_IOC_MAGIC		'I'
#define ION_IOC_ALLOC		_IOWR(ION_IOC_MAGIC, 0, struct ion_allocation_data)
#define ION_IOC_FREE		_IOWR(ION_IOC_MAGIC, 1, struct ion_handle_data)
#define ION_IOC_MAP		_IOWR(ION_IOC_MAGIC, 2, struct ion_fd_data)
#define ION_IOC_SHARE		_IOWR(ION_IOC_MAGIC, 4, struct ion_fd_data)
#define ION_IOC_IMPORT		_IOWR(ION_IOC_MAGIC, 5, struct ion_fd_data)
#define ION_IOC_CUSTOM		_IOWR(ION_IOC_MAGIC, 6, struct ion_custom_data)
#define ION_IOC_SYNC		_IOWR(ION_IOC_MAGIC, 7, struct ion_fd_data)
#define ION_IOC_HEAP_QUERY	_IOWR(ION_IOC_MAGIC, 8, struct ion_heap_query)

/* ABI of the MediaTek 4.19 drivers/staging/android/mtk_ion/mtk/ion_drv.h */

enum ion_cmds {
	ION_CMD_SYSTEM,
	ION_CMD_MULTIMEDIA,
	ION_CMD_MULTIMEDIA_SEC,
};

enum ion_mm_cmds {
	ION_MM_CONFIG_BUFFER,
	ION_MM_SET_DEBUG_INFO,
	ION_MM_GET_DEBUG_INFO,
	ION_MM_SET_SF_BUF_INFO,
	ION_MM_GET_SF_BUF_INFO,
	ION_MM_CONFIG_BUFFER_EXT,
	ION_MM_ACQ_CACHE_POOL,
	ION_MM_QRY_CACHE_POOL,
	ION_MM_GET_IOVA,
	ION_MM_GET_IOVA_EXT,
};

enum ion_sys_cmds {
	ION_SYS_CACHE_SYNC,
	ION_SYS_GET_PHYS,
	ION_SYS_GET_CLIENT,
	ION_SYS_SET_HANDLE_BACKTRACE,
	ION_SYS_SET_CLIENT_NAME,
	ION_SYS_DMA_OP,
};

enum ion_cache_sync_type {
	ION_CACHE_CLEAN_BY_RANGE,
	ION_CACHE_INVALID_BY_RANGE,
	ION_CACHE_FLUSH_BY_RANGE,
	ION_CACHE_CLEAN_BY_RANGE_USE_PA,
	ION_CACHE_INVALID_BY_RANGE_USE_PA,
	ION_CACHE_FLUSH_BY_RANGE_USE_PA,
	ION_CACHE_CLEAN_ALL,
	ION_CACHE_INVALID_ALL,
	ION_CACHE_FLUSH_ALL,
};

enum ion_dma_type {
	ION_DMA_MAP_AREA,
	ION_DMA_UNMAP_AREA,
	ION_DMA_MAP_AREA_VA,
	ION_DMA_UNMAP_AREA_VA,
	ION_DMA_FLUSH_BY_RANGE,
	ION_DMA_FLUSH_BY_RANGE_USE_VA,
	ION_DMA_CACHE_FLUSH_ALL,
};

enum ion_dma_dir {
	ION_DMA_FROM_DEVICE,
	ION_DMA_TO_DEVICE,
	ION_DMA_BIDIRECTIONAL,
};

#define BACKTRACE_SIZE			10
#define ION_MM_DBG_NAME_LEN		48
#define ION_MM_SF_BUF_INFO_LEN		16

/* The handle unions hold a kernel pointer, so they are 8 bytes wide. */
union ion_user_handle {
	__s32 handle;
	__u64 kernel_handle;
};

struct ion_sys_cache_sync_param {
	union ion_user_handle h;
	__u64 va;
	__u32 size;
	__u32 sync_type;
	__u64 iova;
};

struct ion_dma_param {
	union ion_user_handle h;
	__u64 va;
	__u32 size;
	__u32 dma_type;
	__u32 dma_dir;
};

struct ion_sys_get_phys_param {
	union ion_user_handle h;
	__u64 phy_addr;
	__u64 len;
};

struct ion_sys_client_name {
	char name[ION_MM_DBG_NAME_LEN];
};

struct ion_sys_get_client_param {
	__u32 client;
};

struct ion_sys_record_param {
	__s32 group_id;
	__s32 pid;
	__u32 action;
	__u32 address_type;
	__u32 address;
	__u32 length;
	__u32 backtrace[BACKTRACE_SIZE];
	__u32 backtrace_num;
	__u64 handle;
	__u64 client;
	__u64 buffer;
	__u64 file;
	__s32 fd;
};

struct ion_sys_data {
	__u32 sys_cmd;
	union {
		struct ion_sys_cache_sync_param cache_sync_param;
		struct ion_sys_get_phys_param get_phys_param;
		struct ion_sys_get_client_param get_client_param;
		struct ion_sys_client_name client_name_param;
		struct ion_sys_record_param record_param;
		struct ion_dma_param dma_param;
	};
};

struct ion_mm_config_buffer_param {
	union ion_user_handle h;
	__s32 module_id;
	__u32 security;
	__u32 coherent;
	__u32 reserve_iova_start;
	__u32 reserve_iova_end;
};

struct ion_mm_buf_debug_info {
	union ion_user_handle h;
	char dbg_name[ION_MM_DBG_NAME_LEN];
	__u32 value1;
	__u32 value2;
	__u32 value3;
	__u32 value4;
};

struct ion_mm_sf_buf_info {
	union ion_user_handle h;
	__u32 info[ION_MM_SF_BUF_INFO_LEN];
};

struct ion_mm_pool_info {
	__u64 len;
	__u64 align;
	__u32 heap_id_mask;
	__u32 flags;
	__u32 ret;
};

struct ion_mm_get_iova_param {
	union ion_user_handle h;
	__s32 module_id;
	__u32 security;
	__u32 coherent;
	__u32 reserve_iova_start;
	__u32 reserve_iova_end;
	__u64 phy_addr;
	__u64 len;
};

struct ion_mm_data {
	__u32 mm_cmd;
	union {
		struct ion_mm_config_buffer_param config_buffer_param;
		struct ion_mm_buf_debug_info buf_debug_info_param;
		struct ion_mm_sf_buf_info sf_buf_info_param;
		struct ion_mm_pool_info pool_info_param;
		struct ion_mm_get_iova_param get_phys_param;
	};
};

/* 32-bit user space has a 4 byte size_t, so its allocation data differs. */
struct compat_ion_allocation_data {
	compat_size_t len;
	compat_size_t align;
	__u32 heap_id_mask;
	__u32 flags;
	__s32 handle;
};

#define COMPAT_ION_IOC_ALLOC	_IOWR(ION_IOC_MAGIC, 0, \
				      struct compat_ion_allocation_data)

#ifdef CONFIG_COMPAT
/* Layouts from 4.19 drivers/staging/android/mtk_ion/compat_ion.c. */
struct compat_ion_custom_data {
	compat_uint_t cmd;
	compat_ulong_t arg;
};

union compat_ion_user_handle {
	compat_int_t handle;
	compat_uptr_t kernel_handle;
};

struct compat_ion_sys_cache_sync_param {
	union compat_ion_user_handle h;
	compat_uptr_t va;
	compat_size_t size;
	compat_uint_t sync_type;
	compat_u64 iova;
};

struct compat_ion_sys_get_phys_param {
	union compat_ion_user_handle h;
	compat_uint_t phy_addr;
	compat_size_t len;
};

struct compat_ion_dma_param {
	union compat_ion_user_handle h;
	compat_uptr_t va;
	compat_size_t size;
	compat_uint_t dma_type;
	compat_uint_t dma_dir;
};

struct compat_ion_sys_data {
	compat_uint_t sys_cmd;
	union {
		struct compat_ion_sys_cache_sync_param cache_sync_param;
		struct compat_ion_sys_get_phys_param get_phys_param;
		struct ion_sys_get_client_param get_client_param;
		struct ion_sys_client_name client_name_param;
		struct compat_ion_dma_param dma_param;
	};
};

struct compat_ion_mm_config_buf_param {
	union compat_ion_user_handle h;
	compat_uint_t module_id;
	compat_uint_t security;
	compat_uint_t coherent;
	compat_uint_t reserve_iova_start;
	compat_uint_t reserve_iova_end;
};

struct compat_ion_mm_buf_debug_info {
	union compat_ion_user_handle h;
	char dbg_name[ION_MM_DBG_NAME_LEN];
	compat_uint_t value1;
	compat_uint_t value2;
	compat_uint_t value3;
	compat_uint_t value4;
};

struct compat_ion_mm_sf_buf_info {
	union compat_ion_user_handle h;
	compat_uint_t info[ION_MM_SF_BUF_INFO_LEN];
};

struct compat_ion_mm_pool_info {
	compat_size_t len;
	compat_size_t align;
	compat_uint_t heap_id_mask;
	compat_uint_t flags;
	compat_int_t ret;
};

struct compat_ion_mm_get_iova_param {
	union compat_ion_user_handle h;
	compat_uint_t module_id;
	compat_uint_t security;
	compat_uint_t coherent;
	compat_uint_t reserve_iova_start;
	compat_uint_t reserve_iova_end;
	compat_u64 phy_addr;
	compat_size_t len;
};

struct compat_ion_mm_data {
	compat_uint_t mm_cmd;
	union {
		struct compat_ion_mm_config_buf_param config_buffer_param;
		struct compat_ion_mm_buf_debug_info buf_debug_info_param;
		struct compat_ion_mm_sf_buf_info sf_buf_info_param;
		struct compat_ion_mm_pool_info pool_info_param;
		struct compat_ion_mm_get_iova_param get_phys_param;
	};
};

#define COMPAT_ION_IOC_CUSTOM	_IOWR(ION_IOC_MAGIC, 6, \
				      struct compat_ion_custom_data)

static int ion_compat_get_sys_data(struct ion_sys_data *data, void __user *arg)
{
	struct compat_ion_sys_data data32;

	if (copy_from_user(&data32, arg, sizeof(data32)))
		return -EFAULT;
	memset(data, 0, sizeof(*data));
	data->sys_cmd = data32.sys_cmd;
	switch (data->sys_cmd) {
	case ION_SYS_CACHE_SYNC:
		data->cache_sync_param.h.handle = data32.cache_sync_param.h.handle;
		data->cache_sync_param.va = (unsigned long)compat_ptr(data32.cache_sync_param.va);
		data->cache_sync_param.size = data32.cache_sync_param.size;
		data->cache_sync_param.sync_type = data32.cache_sync_param.sync_type;
		data->cache_sync_param.iova = data32.cache_sync_param.iova;
		break;
	case ION_SYS_DMA_OP:
		data->dma_param.h.handle = data32.dma_param.h.handle;
		data->dma_param.va = (unsigned long)compat_ptr(data32.dma_param.va);
		data->dma_param.size = data32.dma_param.size;
		data->dma_param.dma_type = data32.dma_param.dma_type;
		data->dma_param.dma_dir = data32.dma_param.dma_dir;
		break;
	case ION_SYS_GET_PHYS:
		data->get_phys_param.h.handle = data32.get_phys_param.h.handle;
		break;
	case ION_SYS_SET_CLIENT_NAME:
		data->client_name_param = data32.client_name_param;
		break;
	case ION_SYS_GET_CLIENT:
	case ION_SYS_SET_HANDLE_BACKTRACE:
		break;
	default:
		return -ENOTTY;
	}
	return 0;
}

static int ion_compat_put_sys_data(void __user *arg, const struct ion_sys_data *data)
{
	struct compat_ion_sys_data __user *data32 = arg;

	if (data->sys_cmd == ION_SYS_GET_PHYS) {
		if (data->get_phys_param.phy_addr > U32_MAX ||
		    data->get_phys_param.len > U32_MAX)
			return -EOVERFLOW;
		if (put_user(data->get_phys_param.phy_addr, &data32->get_phys_param.phy_addr) ||
		    put_user(data->get_phys_param.len, &data32->get_phys_param.len))
			return -EFAULT;
	} else if (data->sys_cmd == ION_SYS_GET_CLIENT) {
		if (put_user(data->get_client_param.client, &data32->get_client_param.client))
			return -EFAULT;
	}
	return 0;
}

static int ion_compat_get_mm_data(struct ion_mm_data *data, void __user *arg)
{
	struct compat_ion_mm_data data32;

	if (copy_from_user(&data32, arg, sizeof(data32)))
		return -EFAULT;
	memset(data, 0, sizeof(*data));
	data->mm_cmd = data32.mm_cmd;
	switch (data->mm_cmd) {
	case ION_MM_CONFIG_BUFFER:
	case ION_MM_CONFIG_BUFFER_EXT:
		data->config_buffer_param.h.handle = data32.config_buffer_param.h.handle;
		data->config_buffer_param.module_id = data32.config_buffer_param.module_id;
		data->config_buffer_param.security = data32.config_buffer_param.security;
		data->config_buffer_param.coherent = data32.config_buffer_param.coherent;
		data->config_buffer_param.reserve_iova_start =
			data32.config_buffer_param.reserve_iova_start;
		data->config_buffer_param.reserve_iova_end =
			data32.config_buffer_param.reserve_iova_end;
		break;
	case ION_MM_GET_IOVA:
	case ION_MM_GET_IOVA_EXT:
		data->get_phys_param.h.handle = data32.get_phys_param.h.handle;
		data->get_phys_param.module_id = data32.get_phys_param.module_id;
		data->get_phys_param.security = data32.get_phys_param.security;
		data->get_phys_param.coherent = data32.get_phys_param.coherent;
		data->get_phys_param.reserve_iova_start = data32.get_phys_param.reserve_iova_start;
		data->get_phys_param.reserve_iova_end = data32.get_phys_param.reserve_iova_end;
		break;
	case ION_MM_SET_DEBUG_INFO:
	case ION_MM_GET_DEBUG_INFO:
	case ION_MM_SET_SF_BUF_INFO:
	case ION_MM_GET_SF_BUF_INFO:
	case ION_MM_ACQ_CACHE_POOL:
	case ION_MM_QRY_CACHE_POOL:
		/* Native handling only consumes the command for these operations. */
		break;
	default:
		return -ENOTTY;
	}
	return 0;
}

static int ion_compat_put_mm_data(void __user *arg, const struct ion_mm_data *data)
{
	struct compat_ion_mm_data __user *data32 = arg;

	switch (data->mm_cmd) {
	case ION_MM_GET_IOVA:
	case ION_MM_GET_IOVA_EXT:
		if (data->get_phys_param.len > U32_MAX)
			return -EOVERFLOW;
		if (put_user(data->get_phys_param.phy_addr, &data32->get_phys_param.phy_addr) ||
		    put_user(data->get_phys_param.len, &data32->get_phys_param.len))
			return -EFAULT;
		break;
	case ION_MM_GET_DEBUG_INFO:
		if (copy_to_user(data32->buf_debug_info_param.dbg_name,
				data->buf_debug_info_param.dbg_name, ION_MM_DBG_NAME_LEN) ||
		    put_user(data->buf_debug_info_param.value1,
			     &data32->buf_debug_info_param.value1) ||
		    put_user(data->buf_debug_info_param.value2,
			     &data32->buf_debug_info_param.value2) ||
		    put_user(data->buf_debug_info_param.value3,
			     &data32->buf_debug_info_param.value3) ||
		    put_user(data->buf_debug_info_param.value4,
			     &data32->buf_debug_info_param.value4))
			return -EFAULT;
		break;
	case ION_MM_GET_SF_BUF_INFO:
		if (copy_to_user(data32->sf_buf_info_param.info,
				data->sf_buf_info_param.info, sizeof(data->sf_buf_info_param.info)))
			return -EFAULT;
		break;
	case ION_MM_QRY_CACHE_POOL:
		if (put_user(data->pool_info_param.ret, &data32->pool_info_param.ret))
			return -EFAULT;
		break;
	}
	return 0;
}
#endif

/* The heaps of the 4.19 kernel, and the DMA-BUF heaps that replace them */

struct ion_compat_heap {
	const char *name;
	unsigned int type;
	unsigned int id;
	const char *dma_heap;
	const char *dma_heap_uncached;
	struct dma_heap *cached;
	struct dma_heap *uncached;
};

static struct ion_compat_heap ion_compat_heaps[] = {
	{
		.name = "ion_system_heap",
		.type = ION_HEAP_TYPE_SYSTEM,
		.id = ION_HEAP_TYPE_SYSTEM,
		.dma_heap = "system",
		.dma_heap_uncached = "system-uncached",
	}, {
		.name = "ion_mm_heap",
		.type = ION_HEAP_TYPE_MULTIMEDIA,
		.id = ION_HEAP_TYPE_MULTIMEDIA,
		.dma_heap = "mtk_mm",
		.dma_heap_uncached = "mtk_mm-uncached",
	}, {
		/* gralloc takes the buffers of HW_FB usage from here */
		.name = "ion_fb_heap",
		.type = ION_HEAP_TYPE_FB,
		.id = ION_HEAP_TYPE_FB,
		.dma_heap = "mtk_mm",
		.dma_heap_uncached = "mtk_mm-uncached",
	}, {
		.name = "ion_mm_heap_for_camera",
		.type = ION_HEAP_TYPE_MULTIMEDIA,
		.id = ION_HEAP_TYPE_MM_FOR_CAMERA,
		.dma_heap = "mtk_mm",
		.dma_heap_uncached = "mtk_mm-uncached",
	},
};

static DEFINE_MUTEX(ion_compat_heap_lock);

struct ion_compat_client {
	struct mutex lock;
	struct idr handles;
	char name[ION_MM_DBG_NAME_LEN];
};

struct ion_compat_handle {
	struct dma_buf *dmabuf;
	unsigned int refs;
	/* Set by ION_MM_CONFIG_BUFFER/_GET_IOVA, -1 until then */
	int module_id;
	/*
	 * IOVA mapping, created on the first GET_PHYS/GET_IOVA. Protected by
	 * ion_compat_iova_lock. The mt6768 IOMMU is one domain, so an IOVA
	 * mapped for the registered device is valid for every camera port.
	 */
	struct dma_buf_attachment *attach;
	struct sg_table *sgt;
	dma_addr_t iova;
	struct list_head mapped;
};

/*
 * Lock order: client->lock, then ion_compat_iova_lock. The device is
 * registered by camera_mem, which depends on this module and not the other
 * way round.
 */
static DEFINE_MUTEX(ion_compat_iova_lock);
static LIST_HEAD(ion_compat_mapped);
static struct device *ion_compat_iova_dev;
static bool ion_compat_nodev_logged;

/* Called with ion_compat_iova_lock held */
static void ion_compat_unmap_locked(struct ion_compat_handle *handle)
{
	if (!handle->sgt)
		return;

	dma_buf_unmap_attachment_unlocked(handle->attach, handle->sgt,
					  DMA_BIDIRECTIONAL);
	dma_buf_detach(handle->dmabuf, handle->attach);
	list_del(&handle->mapped);
	handle->sgt = NULL;
	handle->attach = NULL;
	handle->iova = 0;
}

static void ion_compat_unmap(struct ion_compat_handle *handle)
{
	mutex_lock(&ion_compat_iova_lock);
	ion_compat_unmap_locked(handle);
	mutex_unlock(&ion_compat_iova_lock);
}

/*
 * Register the device whose IOMMU domain the IOVAs of GET_PHYS/GET_IOVA come
 * from, or NULL when it goes away. Mappings of the previous device are
 * dropped.
 */
void mtk_ion_compat_set_iova_dev(struct device *dev)
{
	struct ion_compat_handle *handle, *tmp;

	mutex_lock(&ion_compat_iova_lock);
	if (dev != ion_compat_iova_dev) {
		list_for_each_entry_safe(handle, tmp, &ion_compat_mapped, mapped)
			ion_compat_unmap_locked(handle);
	}
	ion_compat_iova_dev = dev;
	mutex_unlock(&ion_compat_iova_lock);
}
EXPORT_SYMBOL_GPL(mtk_ion_compat_set_iova_dev);

/* Maps the buffer of a handle on first use. Called with client->lock held. */
static int ion_compat_map_handle(struct ion_compat_handle *handle,
				 dma_addr_t *iova, u64 *len)
{
	struct dma_buf_attachment *attach;
	struct sg_table *sgt;
	int ret = 0;

	mutex_lock(&ion_compat_iova_lock);
	if (!handle->sgt) {
		if (!ion_compat_iova_dev) {
			if (!ion_compat_nodev_logged) {
				ion_compat_nodev_logged = true;
				pr_err("no IOVA device registered, is camera_mem loaded?\n");
			}
			ret = -ENODEV;
			goto out;
		}

		attach = dma_buf_attach(handle->dmabuf, ion_compat_iova_dev);
		if (IS_ERR(attach)) {
			ret = PTR_ERR(attach);
			goto out;
		}
		attach->dma_map_attrs |= DMA_ATTR_SKIP_CPU_SYNC;

		sgt = dma_buf_map_attachment_unlocked(attach, DMA_BIDIRECTIONAL);
		if (IS_ERR(sgt)) {
			ret = PTR_ERR(sgt);
			dma_buf_detach(handle->dmabuf, attach);
			goto out;
		}
		if (!sg_dma_address(sgt->sgl)) {
			dma_buf_unmap_attachment_unlocked(attach, sgt,
							  DMA_BIDIRECTIONAL);
			dma_buf_detach(handle->dmabuf, attach);
			ret = -ENOMEM;
			goto out;
		}

		handle->attach = attach;
		handle->sgt = sgt;
		handle->iova = sg_dma_address(sgt->sgl);
		list_add(&handle->mapped, &ion_compat_mapped);
	}
	*iova = handle->iova;
	*len = handle->dmabuf->size;
out:
	mutex_unlock(&ion_compat_iova_lock);

	return ret;
}

static int ion_compat_get_iova(struct ion_compat_client *client, int id,
			       u64 *iova, u64 *len)
{
	struct ion_compat_handle *handle;
	dma_addr_t addr = 0;
	int ret = -EINVAL;

	mutex_lock(&client->lock);
	handle = idr_find(&client->handles, id);
	if (handle)
		ret = ion_compat_map_handle(handle, &addr, len);
	mutex_unlock(&client->lock);
	if (!ret)
		*iova = addr;

	return ret;
}

static void ion_compat_set_module(struct ion_compat_client *client, int id,
				  int module_id)
{
	struct ion_compat_handle *handle;

	mutex_lock(&client->lock);
	handle = idr_find(&client->handles, id);
	if (handle)
		handle->module_id = module_id;
	mutex_unlock(&client->lock);
}

static struct dma_heap *ion_compat_get_heap(struct ion_compat_heap *heap,
					    bool cached)
{
	struct dma_heap **slot = cached ? &heap->cached : &heap->uncached;
	const char *name = cached ? heap->dma_heap : heap->dma_heap_uncached;

	/*
	 * The heaps are registered by modules that may load after this one,
	 * so look them up on first use.
	 */
	mutex_lock(&ion_compat_heap_lock);
	if (!*slot) {
		*slot = dma_heap_find(name);
		if (!*slot)
			pr_err("no DMA-BUF heap %s for %s\n", name, heap->name);
	}
	mutex_unlock(&ion_compat_heap_lock);

	return *slot;
}

/*
 * Pick the heap of the highest id in the mask, which is the order the 4.19
 * ION core tried them in.
 */
static struct ion_compat_heap *ion_compat_pick_heap(unsigned int mask)
{
	struct ion_compat_heap *best = NULL;
	int i;

	for (i = 0; i < ARRAY_SIZE(ion_compat_heaps); i++) {
		struct ion_compat_heap *heap = &ion_compat_heaps[i];

		if (!(mask & BIT(heap->id)))
			continue;
		if (!best || heap->id > best->id)
			best = heap;
	}

	return best;
}

/* Called with client->lock held */
static int ion_compat_add_handle(struct ion_compat_client *client,
				 struct dma_buf *dmabuf)
{
	struct ion_compat_handle *handle;
	int id;

	idr_for_each_entry(&client->handles, handle, id) {
		if (handle->dmabuf == dmabuf) {
			/* Importing a buffer again gives back its handle. */
			handle->refs++;
			dma_buf_put(dmabuf);
			return id;
		}
	}

	handle = kzalloc(sizeof(*handle), GFP_KERNEL);
	if (!handle)
		return -ENOMEM;

	handle->dmabuf = dmabuf;
	handle->refs = 1;
	handle->module_id = -1;
	INIT_LIST_HEAD(&handle->mapped);

	id = idr_alloc(&client->handles, handle, 1, 0, GFP_KERNEL);
	if (id < 0)
		kfree(handle);

	return id;
}

/* Returns a new reference to the dma-buf of a handle. */
static struct dma_buf *ion_compat_get_dmabuf(struct ion_compat_client *client,
					     int id)
{
	struct ion_compat_handle *handle;
	struct dma_buf *dmabuf = ERR_PTR(-EINVAL);

	mutex_lock(&client->lock);
	handle = idr_find(&client->handles, id);
	if (handle) {
		dmabuf = handle->dmabuf;
		get_dma_buf(dmabuf);
	}
	mutex_unlock(&client->lock);

	return dmabuf;
}

static int ion_compat_alloc(struct ion_compat_client *client, u64 len,
			    unsigned int heap_id_mask, unsigned int flags)
{
	struct ion_compat_heap *heap;
	struct dma_heap *dma_heap;
	struct dma_buf *dmabuf;
	int id;

	heap = ion_compat_pick_heap(heap_id_mask);
	if (!heap) {
		pr_info_ratelimited("%s: no heap for mask 0x%x\n",
				    client->name, heap_id_mask);
		return -ENODEV;
	}

	dma_heap = ion_compat_get_heap(heap, flags & ION_FLAG_CACHED);
	if (!dma_heap)
		return -ENODEV;

	if (!len || len > SIZE_MAX - PAGE_SIZE)
		return -EINVAL;

	dmabuf = dma_heap_buffer_alloc(dma_heap, PAGE_ALIGN(len),
				       O_RDWR | O_CLOEXEC, 0);
	if (IS_ERR(dmabuf))
		return PTR_ERR(dmabuf);

	mutex_lock(&client->lock);
	id = ion_compat_add_handle(client, dmabuf);
	mutex_unlock(&client->lock);
	if (id < 0)
		dma_buf_put(dmabuf);

	return id;
}

static int ion_compat_free(struct ion_compat_client *client, int id)
{
	struct ion_compat_handle *handle;
	struct dma_buf *dmabuf = NULL;

	mutex_lock(&client->lock);
	handle = idr_find(&client->handles, id);
	if (handle && !--handle->refs) {
		idr_remove(&client->handles, id);
		dmabuf = handle->dmabuf;
		ion_compat_unmap(handle);
		kfree(handle);
	}
	mutex_unlock(&client->lock);

	if (!handle)
		return -EINVAL;
	if (dmabuf)
		dma_buf_put(dmabuf);

	return 0;
}

static int ion_compat_share(struct ion_compat_client *client, int id)
{
	struct dma_buf *dmabuf;
	int fd;

	dmabuf = ion_compat_get_dmabuf(client, id);
	if (IS_ERR(dmabuf))
		return PTR_ERR(dmabuf);

	fd = dma_buf_fd(dmabuf, O_CLOEXEC);
	if (fd < 0)
		dma_buf_put(dmabuf);

	return fd;
}

static int ion_compat_import(struct ion_compat_client *client, int fd)
{
	struct dma_buf *dmabuf;
	int id;

	dmabuf = dma_buf_get(fd);
	if (IS_ERR(dmabuf))
		return PTR_ERR(dmabuf);

	mutex_lock(&client->lock);
	id = ion_compat_add_handle(client, dmabuf);
	mutex_unlock(&client->lock);
	if (id < 0)
		dma_buf_put(dmabuf);

	return id;
}

/*
 * Clean makes the CPU writes visible to devices, invalidate drops the stale
 * lines before the CPU reads what a device wrote, and flush does both, in
 * that order so that no CPU write is lost.
 */
static int ion_compat_cache_sync(struct dma_buf *dmabuf, bool clean,
				 bool invalidate)
{
	int ret = 0;

	if (clean)
		ret = dma_buf_end_cpu_access(dmabuf, DMA_TO_DEVICE);
	if (!ret && invalidate)
		ret = dma_buf_begin_cpu_access(dmabuf, DMA_FROM_DEVICE);

	return ret;
}

static int ion_compat_handle_sync(struct ion_compat_client *client, int id,
				  bool clean, bool invalidate)
{
	struct dma_buf *dmabuf;
	int ret;

	dmabuf = ion_compat_get_dmabuf(client, id);
	if (IS_ERR(dmabuf))
		return PTR_ERR(dmabuf);

	ret = ion_compat_cache_sync(dmabuf, clean, invalidate);
	dma_buf_put(dmabuf);

	return ret;
}

static int ion_compat_fd_sync(int fd)
{
	struct dma_buf *dmabuf;
	int ret;

	dmabuf = dma_buf_get(fd);
	if (IS_ERR(dmabuf))
		return PTR_ERR(dmabuf);

	ret = ion_compat_cache_sync(dmabuf, true, false);
	dma_buf_put(dmabuf);

	return ret;
}

static int ion_compat_heap_query(struct ion_heap_query *query)
{
	struct ion_heap_data __user *heaps = u64_to_user_ptr(query->heaps);
	unsigned int cnt = ARRAY_SIZE(ion_compat_heaps);
	int i;

	if (!heaps) {
		query->cnt = cnt;
		return 0;
	}

	cnt = min(cnt, query->cnt);
	for (i = 0; i < cnt; i++) {
		struct ion_heap_data data = {
			.type = ion_compat_heaps[i].type,
			.heap_id = ion_compat_heaps[i].id,
		};

		strscpy(data.name, ion_compat_heaps[i].name, sizeof(data.name));
		if (copy_to_user(&heaps[i], &data, sizeof(data)))
			return -EFAULT;
	}
	query->cnt = cnt;

	return 0;
}

static int ion_compat_sys_cmd(struct ion_compat_client *client,
			      void __user *arg, bool compat)
{
	struct ion_sys_data data;
	int ret = 0;

#ifdef CONFIG_COMPAT
	if (compat)
		ret = ion_compat_get_sys_data(&data, arg);
	else
#endif
		ret = copy_from_user(&data, arg, sizeof(data)) ? -EFAULT : 0;
	if (ret)
		return ret;

	switch (data.sys_cmd) {
	case ION_SYS_CACHE_SYNC: {
		struct ion_sys_cache_sync_param *p = &data.cache_sync_param;
		bool clean = false, invalidate = false;

		switch (p->sync_type) {
		case ION_CACHE_CLEAN_BY_RANGE:
		case ION_CACHE_CLEAN_BY_RANGE_USE_PA:
			clean = true;
			break;
		case ION_CACHE_INVALID_BY_RANGE:
		case ION_CACHE_INVALID_BY_RANGE_USE_PA:
			invalidate = true;
			break;
		case ION_CACHE_FLUSH_BY_RANGE:
		case ION_CACHE_FLUSH_BY_RANGE_USE_PA:
			clean = invalidate = true;
			break;
		default:
			/* There is no set/way maintenance from EL1 on arm64. */
			return 0;
		}
		return ion_compat_handle_sync(client, p->h.handle, clean,
					      invalidate);
	}
	case ION_SYS_DMA_OP: {
		struct ion_dma_param *p = &data.dma_param;

		if (p->dma_type == ION_DMA_CACHE_FLUSH_ALL)
			return 0;
		return ion_compat_handle_sync(client, p->h.handle,
					      p->dma_dir != ION_DMA_FROM_DEVICE,
					      p->dma_dir != ION_DMA_TO_DEVICE);
	}
	case ION_SYS_SET_CLIENT_NAME:
		mutex_lock(&client->lock);
		strscpy(client->name, data.client_name_param.name,
			sizeof(client->name));
		mutex_unlock(&client->lock);
		return 0;
	case ION_SYS_GET_CLIENT:
		data.get_client_param.client = task_tgid_vnr(current);
		break;
	case ION_SYS_SET_HANDLE_BACKTRACE:
		return 0;
	case ION_SYS_GET_PHYS: {
		struct ion_sys_get_phys_param *p = &data.get_phys_param;
		u64 iova, len;

		/* There are no physical addresses here, the IOVA stands in. */
		ret = ion_compat_get_iova(client, p->h.handle, &iova, &len);
		if (ret) {
			p->phy_addr = 0;
			p->len = 0;
			return ret;
		}
		p->phy_addr = iova;
		p->len = len;
		break;
	}
	default:
		pr_info_ratelimited("%s: unsupported system command %u\n",
				    client->name, data.sys_cmd);
		return -EINVAL;
	}

#ifdef CONFIG_COMPAT
	if (compat)
		return ion_compat_put_sys_data(arg, &data);
#endif
	if (copy_to_user(arg, &data, sizeof(data)))
		ret = -EFAULT;

	return ret;
}

static int ion_compat_mm_cmd(struct ion_compat_client *client,
			     void __user *arg, bool compat)
{
	struct ion_mm_data data;
	int ret;

#ifdef CONFIG_COMPAT
	if (compat)
		ret = ion_compat_get_mm_data(&data, arg);
	else
#endif
		ret = copy_from_user(&data, arg, sizeof(data)) ? -EFAULT : 0;
	if (ret)
		return ret;

	switch (data.mm_cmd) {
	case ION_MM_CONFIG_BUFFER:
	case ION_MM_CONFIG_BUFFER_EXT:
		/* The port is only recorded, the IOMMU is one domain. */
		ion_compat_set_module(client, data.config_buffer_param.h.handle,
				      data.config_buffer_param.module_id);
		return 0;
	case ION_MM_GET_IOVA:
	case ION_MM_GET_IOVA_EXT: {
		struct ion_mm_get_iova_param *p = &data.get_phys_param;
		u64 iova, len;
		int ret;

		/* The same checks as 4.19 ion_mm_heap.c:2113 and :2150 */
		if (!p->h.handle || p->module_id < 0)
			return -EFAULT;

		ion_compat_set_module(client, p->h.handle, p->module_id);
		ret = ion_compat_get_iova(client, p->h.handle, &iova, &len);
		if (ret)
			return ret;
		p->phy_addr = iova;
		p->len = len;
		break;
	}
	case ION_MM_SET_DEBUG_INFO:
	case ION_MM_SET_SF_BUF_INFO:
	case ION_MM_ACQ_CACHE_POOL:
		/* IOMMU ports are configured by the importing drivers now. */
		return 0;
	case ION_MM_GET_DEBUG_INFO:
		memset(data.buf_debug_info_param.dbg_name, 0,
		       sizeof(data.buf_debug_info_param.dbg_name));
		data.buf_debug_info_param.value1 = 0;
		data.buf_debug_info_param.value2 = 0;
		data.buf_debug_info_param.value3 = 0;
		data.buf_debug_info_param.value4 = 0;
		break;
	case ION_MM_GET_SF_BUF_INFO:
		memset(data.sf_buf_info_param.info, 0,
		       sizeof(data.sf_buf_info_param.info));
		break;
	case ION_MM_QRY_CACHE_POOL:
		data.pool_info_param.ret = 0;
		break;
	default:
		pr_info_ratelimited("%s: unsupported multimedia command %u\n",
				    client->name, data.mm_cmd);
		return -EINVAL;
	}

#ifdef CONFIG_COMPAT
	if (compat)
		return ion_compat_put_mm_data(arg, &data);
#endif
	if (copy_to_user(arg, &data, sizeof(data)))
		return -EFAULT;

	return 0;
}

static int ion_compat_custom(struct ion_compat_client *client,
			     struct ion_custom_data *data)
{
	void __user *arg = u64_to_user_ptr(data->arg);

	switch (data->cmd) {
	case ION_CMD_SYSTEM:
		return ion_compat_sys_cmd(client, arg, false);
	case ION_CMD_MULTIMEDIA:
		return ion_compat_mm_cmd(client, arg, false);
	default:
		return -EINVAL;
	}
}

static long ion_compat_ioctl(struct file *file, unsigned int cmd,
			     unsigned long arg)
{
	struct ion_compat_client *client = file->private_data;
	void __user *uarg = (void __user *)arg;
	union {
		struct ion_allocation_data alloc;
		struct ion_fd_data fd;
		struct ion_handle_data handle;
		struct ion_custom_data custom;
		struct ion_heap_query query;
	} data;
	int ret;

	if (_IOC_SIZE(cmd) > sizeof(data))
		return -EINVAL;
	if (copy_from_user(&data, uarg, _IOC_SIZE(cmd)))
		return -EFAULT;

	switch (cmd) {
	case ION_IOC_ALLOC:
		ret = ion_compat_alloc(client, data.alloc.len,
				       data.alloc.heap_id_mask,
				       data.alloc.flags);
		if (ret < 0)
			return ret;
		data.alloc.handle = ret;
		break;
	case ION_IOC_FREE:
		/*
		 * libion tells the legacy ABI from the new one by freeing
		 * handle 0, which has to fail with anything but -ENOTTY.
		 */
		return ion_compat_free(client, data.handle.handle);
	case ION_IOC_MAP:
	case ION_IOC_SHARE:
		ret = ion_compat_share(client, data.fd.handle);
		if (ret < 0)
			return ret;
		data.fd.fd = ret;
		break;
	case ION_IOC_IMPORT:
		ret = ion_compat_import(client, data.fd.fd);
		if (ret < 0)
			return ret;
		data.fd.handle = ret;
		break;
	case ION_IOC_SYNC:
		return ion_compat_fd_sync(data.fd.fd);
	case ION_IOC_CUSTOM:
		return ion_compat_custom(client, &data.custom);
	case ION_IOC_HEAP_QUERY:
		ret = ion_compat_heap_query(&data.query);
		if (ret)
			return ret;
		break;
	default:
		return -ENOTTY;
	}

	if (copy_to_user(uarg, &data, _IOC_SIZE(cmd)))
		return -EFAULT;

	return 0;
}

#ifdef CONFIG_COMPAT
static long ion_compat_compat_ioctl(struct file *file, unsigned int cmd,
				    unsigned long arg)
{
	struct ion_compat_client *client = file->private_data;
	struct compat_ion_allocation_data data;
	struct compat_ion_custom_data custom;
	void __user *uarg = compat_ptr(arg);
	int ret;

	switch (cmd) {
	case COMPAT_ION_IOC_CUSTOM:
		if (copy_from_user(&custom, uarg, sizeof(custom)))
			return -EFAULT;
		switch (custom.cmd) {
		case ION_CMD_SYSTEM:
			return ion_compat_sys_cmd(client, compat_ptr(custom.arg), true);
		case ION_CMD_MULTIMEDIA:
			return ion_compat_mm_cmd(client, compat_ptr(custom.arg), true);
		default:
			pr_info_ratelimited("unsupported 32-bit custom command %u\n", custom.cmd);
			return -ENOTTY;
		}
	case COMPAT_ION_IOC_ALLOC:
		if (copy_from_user(&data, uarg, sizeof(data)))
			return -EFAULT;
		ret = ion_compat_alloc(client, data.len, data.heap_id_mask,
				       data.flags);
		if (ret < 0)
			return ret;
		data.handle = ret;
		if (copy_to_user(uarg, &data, sizeof(data)))
			return -EFAULT;
		return 0;
	case ION_IOC_FREE:
	case ION_IOC_MAP:
	case ION_IOC_SHARE:
	case ION_IOC_IMPORT:
	case ION_IOC_SYNC:
	case ION_IOC_HEAP_QUERY:
		/* These have the same layout for 32-bit user space. */
		return ion_compat_ioctl(file, cmd, (unsigned long)uarg);
	default:
		return -ENOTTY;
	}
}
#endif

static int ion_compat_open(struct inode *inode, struct file *file)
{
	struct ion_compat_client *client;

	client = kzalloc(sizeof(*client), GFP_KERNEL);
	if (!client)
		return -ENOMEM;

	mutex_init(&client->lock);
	idr_init(&client->handles);
	__get_task_comm(client->name, sizeof(client->name), current->group_leader);
	file->private_data = client;

	return 0;
}

static int ion_compat_release(struct inode *inode, struct file *file)
{
	struct ion_compat_client *client = file->private_data;
	struct ion_compat_handle *handle;
	int id;

	idr_for_each_entry(&client->handles, handle, id) {
		ion_compat_unmap(handle);
		dma_buf_put(handle->dmabuf);
		kfree(handle);
	}
	idr_destroy(&client->handles);
	kfree(client);

	return 0;
}

static const struct file_operations ion_compat_fops = {
	.owner = THIS_MODULE,
	.open = ion_compat_open,
	.release = ion_compat_release,
	.unlocked_ioctl = ion_compat_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = ion_compat_compat_ioctl,
#endif
};

static struct miscdevice ion_compat_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "ion",
	.fops = &ion_compat_fops,
	/*
	 * Allocators and the mappers in every app process open it, and
	 * current ueventd rules no longer have an entry for it.
	 */
	.mode = 0666,
};

static int __init ion_compat_init(void)
{
	return misc_register(&ion_compat_dev);
}

static void __exit ion_compat_exit(void)
{
	int i;

	misc_deregister(&ion_compat_dev);

	for (i = 0; i < ARRAY_SIZE(ion_compat_heaps); i++) {
		if (ion_compat_heaps[i].cached)
			dma_heap_put(ion_compat_heaps[i].cached);
		if (ion_compat_heaps[i].uncached)
			dma_heap_put(ion_compat_heaps[i].uncached);
	}
}

module_init(ion_compat_init);
module_exit(ion_compat_exit);

MODULE_DESCRIPTION("Legacy MediaTek ION interface on top of DMA-BUF heaps");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS(DMA_BUF);
