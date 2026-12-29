// SPDX-License-Identifier: GPL-2.0
/* Selene 4.19 disp_session ABI over the single OVL0 DRM path. */
#include <linux/compat.h>
#include <linux/delay.h>
#include <linux/dma-buf.h>
#include <linux/file.h>
#include <linux/fdtable.h>
#include <linux/miscdevice.h>
#include <linux/sync_file.h>
#include <drm/drm_atomic.h>
#include <drm/drm_drv.h>
#include <drm/drm_atomic_uapi.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_vblank.h>
#include <uapi/drm/mediatek_drm.h>
#include "mtk_drm_crtc.h"
#include "mtk_drm_ddp_comp.h"
#include "mtk_drm_drv.h"
#include "mtk_drm_fb.h"
#include "mtk_drm_gem.h"
#include "mtk_drm_plane.h"
#include "mtk_drm_session.h"
#include "mtk_sync.h"
#include "mtk_fence.h"
#include "mtk_disp_mgr_compat.h"

#define OVL_COUNT 4
#define PRIMARY MAKE_MTK_SESSION(MTK_SESSION_PRIMARY, 0)

/* Pointer fields are wire padding only. Never trust a caller's DMA address. */
struct source {
	u32 kind, security, fmt, src_alpha, dst_alpha, range, dataspace;
	u32 rotation, type, video_rotation, index;
	s32 fence;
};
struct geometry {
	u16 dirty, vpitch, pitch, x, y, w, h, dx, dy, dw, dh;
	u8 blend, alpha, surface, key, id, enable, direct, sharp, identity,
		connected, ext, compress;
};
struct input {
	u64 va, pa;
	struct source src;
	u64 sync;
	u32 key, seq, color;
	u64 roi;
	struct geometry g;
};
struct input32 {
	u32 va, pa;
	struct source src;
	u32 sync, key, seq, color, roi;
	struct geometry g;
};
struct frame {
	u32 setter, sid, count;
	struct input layers[12];
	u32 overlap, constants;
	struct input constant;
	u32 output;
	u64 out[10];
	u32 mode, present;
	u8 tail[120];
};
struct frame32 {
	u32 setter, sid, count;
	struct input32 layers[12];
	u32 overlap, constants;
	struct input32 constant;
	u32 output, out[15], mode, present;
	u32 tail[25];
};
static_assert(sizeof(struct input) == 136);
static_assert(offsetof(struct input, g.id) == 122);
static_assert(sizeof(struct input32) == 112);
static_assert(sizeof(struct frame) == 2008);
static_assert(sizeof(struct frame32) == 1648);
static_assert(offsetof(struct frame, present) == 1884);
static_assert(offsetof(struct frame32, present) == 1544);

struct buffer {
	u32 sid, layer, enabled;
	s32 ion;
	u32 sync, index;
	s32 fd;
	u32 interface;
	s32 interface_fd;
};
struct vsync_info {
	u32 sid, count;
	u64 ts;
	u32 fps, pad;
};
static_assert(sizeof(struct buffer) == 36);
static_assert(sizeof(struct vsync_info) == 24);

struct cached {
	struct drm_gem_object *gem;
	u32 idx, layer;
};
struct manager {
	struct drm_device *dev;
	struct cached cache[64];
	u32 present, limit;
	bool session;
};
static DEFINE_MUTEX(mgr_lock);
static struct manager mgr;

static void drop_buffer(struct cached *b)
{
	if (b->gem)
		drm_gem_object_put(b->gem);
	b->gem = NULL;
}

/* The CRTC CMDQ completion releases NEXT_BUFF_IDX - 1 for scanout
 * and NEXT_BUFF_IDX on disable. Keep imports until that timeline advances.
 */
static struct cached *lookup(u32 layer, u32 idx)
{
	struct cached *b, *free = NULL;
	int i;
	for (i = 0; i < ARRAY_SIZE(mgr.cache); i++) {
		struct mtk_fence_info *tl;
		b = &mgr.cache[i];
		if (b->gem) {
			tl = mtk_fence_get_layer_info(PRIMARY, b->layer);
			if (tl && b->idx <= READ_ONCE(tl->timeline_idx))
				drop_buffer(b);
		}
		if (!b->gem)
			free = b;
		else if (b->layer == layer && b->idx == idx)
			return b;
	}
	return idx ? NULL : free;
}

static bool contiguous(struct mtk_drm_gem_obj *obj)
{
	struct scatterlist *sg;
	dma_addr_t next = obj->dma_addr;
	int i;

	if (!obj->sg || !next)
		return false;
	for_each_sgtable_dma_sg (obj->sg, sg, i) {
		if (sg_dma_address(sg) != next)
			return false;
		next += sg_dma_len(sg);
	}
	return next - obj->dma_addr >= obj->size;
}

static int prepare(void __user *arg, bool output)
{
	struct buffer v;
	struct dma_buf *buf;
	struct cached *b;
	struct mtk_fence_info *tl;
	struct fence_data f = {};
	struct mtk_fence_buf_info *info;
	struct drm_gem_object *gem;
	int ret;
	if (copy_from_user(&v, arg, sizeof(v)))
		return -EFAULT;
	if (!mgr.session || v.sid != PRIMARY ||
	    (!output && v.layer >= OVL_COUNT))
		return -EINVAL;
	v.fd = v.interface_fd = -1;
	v.index = v.interface = 0;
	if (!v.enabled || v.ion < 0)
		return copy_to_user(arg, &v, sizeof(v)) ? -EFAULT : 0;
	if (output)
		v.layer = mtk_fence_get_output_timeline_id();
	b = lookup(v.layer, 0);
	if (!b)
		return -ENOSPC;
	tl = mtk_fence_get_layer_info(PRIMARY, v.layer);
	if (!tl || !tl->timeline)
		return -ENODEV;
	buf = mtk_drm_gem_ion_import_handle(v.ion);
	if (!buf)
		return -EBADF;
	gem = mtk_gem_prime_import(mgr.dev, buf);
	mtk_drm_gem_ion_free_handle(buf, __func__, __LINE__);
	if (IS_ERR_OR_NULL(gem))
		return gem ? PTR_ERR(gem) : -ENOMEM;
	if (!gem->import_attach || to_mtk_gem_obj(gem)->size > U32_MAX ||
	    to_mtk_gem_obj(gem)->sec || !contiguous(to_mtk_gem_obj(gem))) {
		drm_gem_object_put(gem);
		return -EACCES;
	}
	info = mtk_fence_alloc_buf_info();
	if (!info) {
		drm_gem_object_put(gem);
		return -ENOMEM;
	}
	mutex_lock(&tl->sync_lock);
	f.value = ++tl->fence_idx;
	ret = mtk_sync_fence_create(tl->timeline, &f);
	if (ret) {
		tl->fence_idx--;
		kfree(info);
	} else {
		/* A separate dma-buf reference belongs to mtk_release_fence(). */
		get_dma_buf(gem->import_attach->dmabuf);
		*info = (struct mtk_fence_buf_info){
			.idx = f.value,
			.fence = f.fence,
			.buf_hnd = gem->import_attach->dmabuf,
			.mva = to_mtk_gem_obj(gem)->dma_addr,
			.size = to_mtk_gem_obj(gem)->size,
			.ts_create = sched_clock(),
			.buf_state = create
		};
		list_add_tail(&info->list, &tl->buf_list);
	}
	mutex_unlock(&tl->sync_lock);
	if (ret) {
		drm_gem_object_put(gem);
		return ret;
	}
	*b = (struct cached){ gem, f.value, v.layer };
	v.index = f.value;
	v.fd = f.fence;
	if (copy_to_user(arg, &v, sizeof(v))) {
		struct mtk_fence_buf_info *entry;

		close_fd(v.fd);
		/* Do not advance past an older buffer still being scanned out. */
		mutex_lock(&tl->sync_lock);
		list_for_each_entry (entry, &tl->buf_list, list) {
			if (entry->idx != v.index)
				continue;
			list_del(&entry->list);
			mtk_drm_gem_ion_free_handle(entry->buf_hnd, __func__,
						    __LINE__);
			kfree(entry);
			break;
		}
		mutex_unlock(&tl->sync_lock);
		drop_buffer(b);
		return -EFAULT;
	}
	return 0;
}

static u32 fourcc(u32 fmt, bool *premul)
{
	/* Legacy byte order vs DRM little-endian component names. */
	static const u32 formats[] = {
		[1] = DRM_FORMAT_RGB565, DRM_FORMAT_BGR888,
		DRM_FORMAT_RGB888,	 DRM_FORMAT_BGRA8888,
		DRM_FORMAT_RGBA8888,	 DRM_FORMAT_ABGR8888,
		DRM_FORMAT_ARGB8888,	 DRM_FORMAT_YUYV,
		DRM_FORMAT_BGRX8888,	 DRM_FORMAT_RGBX8888,
		DRM_FORMAT_XBGR8888,	 DRM_FORMAT_XRGB8888,
		DRM_FORMAT_UYVY,	 [17] = DRM_FORMAT_BGRA8888,
		DRM_FORMAT_RGBA8888,	 DRM_FORMAT_ABGR8888,
		DRM_FORMAT_ARGB8888,	 [22] = DRM_FORMAT_ABGR2101010,
		DRM_FORMAT_ABGR2101010,	 DRM_FORMAT_ABGR16161616F,
		DRM_FORMAT_ABGR16161616F
	};
	u32 id = fmt >> 8;
	if (id >= ARRAY_SIZE(formats) || !formats[id] ||
	    drm_format_info(formats[id])->cpp[0] != (fmt & 255))
		return 0;
	*premul = (id >= 17 && id <= 20) || id == 23 || id == 25;
	return formats[id];
}

static int set_plane(struct drm_atomic_state *state, struct drm_crtc *crtc,
		     int i, struct input *in)
{
	struct drm_plane *plane = &to_mtk_crtc(crtc)->planes[i].base;
	struct drm_plane_state *ps = drm_atomic_get_plane_state(state, plane);
	struct mtk_plane_state *ms;
	struct drm_mode_fb_cmd2 cmd = {};
	struct drm_framebuffer *fb;
	struct geometry *g;
	struct cached *b = NULL;
	bool premul = false, dim = in && in->src.kind == DISP_BUFFER_ALPHA;
	int ret;
	if (IS_ERR(ps))
		return PTR_ERR(ps);
	ms = to_mtk_plane_state(ps);
	ms->comp_state =
		(struct mtk_plane_comp_state){ .comp_id = DDP_COMPONENT_OVL0,
					       .lye_id = i };
	ms->crtc = crtc;
	memset(ms->prop_val, 0, sizeof(ms->prop_val));
	if (in && !dim && in->src.index)
		b = lookup(i, in->src.index);
	if (!b && !dim) {
		ms->pending.enable = false;
		drm_atomic_set_fb_for_plane(ps, NULL);
		return drm_atomic_set_crtc_for_plane(ps, NULL);
	}
	g = &in->g;
	if (!g->dw || !g->dh || g->dx + g->dw > crtc->state->mode.hdisplay ||
	    g->dy + g->dh > crtc->state->mode.vdisplay)
		return -EINVAL;
	if (dim) {
		g->x = g->y = 0;
		g->pitch = g->w = g->dw;
		g->h = g->dh;
		cmd.pixel_format = DRM_FORMAT_C8;
		ms->prop_val[PLANE_PROP_DIM_COLOR] = in->color;
	} else {
		if (in->src.security || in->src.rotation || g->compress ||
		    g->key || g->w != g->dw || g->h != g->dh ||
		    g->x + g->w > g->pitch || g->pitch > 8192 ||
		    g->y + g->h > 8192)
			return -EINVAL;
		cmd.pixel_format = fourcc(in->src.fmt, &premul);
		if (!cmd.pixel_format)
			return -EINVAL;
		cmd.modifier[0] = premul ? MTK_FMT_PREMULTIPLIED : 0;
		ms->prop_val[PLANE_PROP_NEXT_BUFF_IDX] = b->idx;
		ms->prop_val[PLANE_PROP_DATASPACE] = in->src.dataspace;
		ms->prop_val[PLANE_PROP_VPITCH] = g->vpitch;
	}
	cmd.width = g->pitch;
	cmd.height = g->y + g->h;
	cmd.pitches[0] = cmd.width * drm_format_info(cmd.pixel_format)->cpp[0];
	if (b) {
		if ((u64)cmd.pitches[0] * cmd.height >
		    to_mtk_gem_obj(b->gem)->size)
			return -EINVAL;
		if (!mtk_update_buf_info(PRIMARY, i, b->idx,
					 g->y * cmd.pitches[0] +
						 g->x * (in->src.fmt & 255),
					 in->seq))
			return -ESTALE;
		drm_gem_object_get(b->gem);
	}
	fb = mtk_drm_framebuffer_create(mgr.dev, &cmd, b ? b->gem : NULL);
	if (IS_ERR(fb)) {
		if (b)
			drm_gem_object_put(b->gem);
		return PTR_ERR(fb);
	}
	drm_atomic_set_fb_for_plane(ps, fb);
	drm_framebuffer_put(fb);
	ret = drm_atomic_set_crtc_for_plane(ps, crtc);
	if (ret)
		return ret;
	ps->src_x = g->x << 16;
	ps->src_y = g->y << 16;
	ps->src_w = g->w << 16;
	ps->src_h = g->h << 16;
	ps->crtc_x = g->dx;
	ps->crtc_y = g->dy;
	ps->crtc_w = g->dw;
	ps->crtc_h = g->dh;
	ps->alpha = g->blend ? g->alpha * 257 : 0xffff;
	return 0;
}

static int submit(struct drm_crtc *crtc, struct frame *f)
{
	struct mtk_drm_private *priv = mgr.dev->dev_private;
	struct drm_modeset_acquire_ctx ctx;
	struct drm_atomic_state *state;
	struct drm_crtc_state *cs;
	struct mtk_crtc_state *ms;
	struct input *layers[OVL_COUNT] = {};
	int i, ret;
	bool opening;
	if (!mgr.session || f->sid != PRIMARY || f->count > 12 ||
	    f->constants || f->present > mgr.present)
		return -EINVAL;
	for (i = 0; i < f->count; i++) {
		struct input *in = &f->layers[i];
		int id = in->g.id;
		if (!in->g.enable)
			continue;
		if (id >= mgr.limit || layers[id])
			return -EINVAL;
		layers[id] = in;
		if (in->src.kind != DISP_BUFFER_ALPHA && in->src.fence >= 0) {
			struct dma_fence *acquire =
				sync_file_get_fence(in->src.fence);
			long left;
			if (!acquire)
				return -EBADF;
			left = dma_fence_wait_timeout(acquire, true, HZ);
			ret = dma_fence_get_status(acquire);
			dma_fence_put(acquire);
			if (left <= 0)
				return left ?: -ETIMEDOUT;
			if (ret < 0)
				return ret;
		}
	}
	if (!selene_fbdev_ready())
		return -EAGAIN;
	state = drm_atomic_state_alloc(mgr.dev);
	if (!state)
		return -ENOMEM;
	DRM_MODESET_LOCK_ALL_BEGIN(mgr.dev, ctx, 0, ret);
	state->acquire_ctx = &ctx;
	cs = drm_atomic_get_crtc_state(state, crtc);
	if (IS_ERR(cs)) {
		ret = PTR_ERR(cs);
		goto unlock;
	}
	if (!cs->active || to_mtk_crtc(crtc)->ddp_mode == DDP_NO_USE) {
		ret = -EAGAIN;
		goto unlock;
	}
	ms = to_mtk_crtc_state(cs);
	ms->prop_val[CRTC_PROP_LYE_IDX] = 0;
	ms->prop_val[CRTC_PROP_USER_SCEN] = 0;
	ms->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE] = 0;
	ms->prop_val[CRTC_PROP_PRES_FENCE_IDX] = f->present;
	for (i = 0; i < OVL_COUNT; i++) {
		ret = set_plane(state, crtc, i, layers[i]);
		if (ret)
			goto unlock;
	}
	/* No layering blob exists to arrange pending_usage_update. Do this
  * under modeset locks before atomic_begin or SPHRT skips the packet.
  */
	opening = priv->usage[0] == DISP_OPENING;
	if (opening)
		priv->usage[0] = DISP_ENABLE;
	ret = drm_atomic_commit(state);
	if (ret && opening)
		priv->usage[0] = DISP_OPENING;
unlock:
	if (ret)
		drm_atomic_state_clear(state);
	DRM_MODESET_LOCK_ALL_END(mgr.dev, ctx, ret);
	drm_atomic_state_put(state);
	return ret;
}

/* WDMA is absent from the direct-link path. Retire an unused output
 * without claiming that a mirror was rendered. */
static int output_buffer(u32 index)
{
	u32 tl = mtk_fence_get_output_timeline_id();
	if (!index || !lookup(tl, index))
		return 0;
	mtk_release_fence(PRIMARY, tl, index);
	return -EOPNOTSUPP;
}

static int frame_ioctl(struct drm_crtc *crtc, void __user *arg, bool compat,
		       bool full)
{
	struct frame *f = kzalloc(sizeof(*f), GFP_KERNEL);
	int i, ret = -EFAULT;
	u32 output_idx = 0;
	if (!f)
		return -ENOMEM;
	if (compat) {
		struct frame32 *v = memdup_user(
			arg,
			full ? sizeof(*v) : offsetof(struct frame32, overlap));
		if (IS_ERR(v)) {
			ret = PTR_ERR(v);
			goto out;
		}
		f->sid = v->sid;
		f->count = v->count;
		for (i = 0; i < 12; i++) {
			f->layers[i].src = v->layers[i].src;
			f->layers[i].g = v->layers[i].g;
			f->layers[i].color = v->layers[i].color;
		}
		if (full) {
			f->present = v->present;
			f->constants = v->constants;
			if (v->output)
				output_idx = v->out[10];
		}
		kfree(v);
	} else {
		if (copy_from_user(f, arg,
				   full ? sizeof(*f) :
					  offsetof(struct frame, overlap)))
			goto out;
		if (f->output)
			output_idx = (u32)f->out[6];
	}
	if (!full)
		f->present = mgr.present;
	if (f->present == U32_MAX)
		f->present = 0;
	if (f->sid != PRIMARY || !mgr.session) {
		ret = -EINVAL;
		goto out;
	}
	ret = output_buffer(output_idx);
	if (!ret)
		ret = submit(crtc, f);
out:
	kfree(f);
	return ret;
}

static int present_fence(struct drm_crtc *crtc, void __user *arg)
{
	struct drm_mtk_fence pf = { .crtc_id = crtc->base.id, .fence_fd = -1 };
	u32 v[3];
	int ret;
	if (get_user(v[0], (u32 __user *)arg))
		return -EFAULT;
	if (v[0] == PRIMARY) {
		if (!mgr.session)
			return -EINVAL;
		ret = mtk_drm_crtc_getfence_ioctl(mgr.dev, &pf, NULL);
		if (ret)
			return ret;
		mgr.present = pf.fence_idx;
	}
	v[1] = pf.fence_fd;
	v[2] = pf.fence_idx;
	if (copy_to_user(arg, v, sizeof(v))) {
		if (pf.fence_fd >= 0)
			close_fd(pf.fence_fd);
		return -EFAULT;
	}
	return 0;
}

static void destroy_session(void)
{
	struct drm_mtk_session s = { .session_id = PRIMARY };
	int i;
	if (!mgr.session)
		return;
	for (i = 0; i < ARRAY_SIZE(mgr.cache); i++)
		drop_buffer(&mgr.cache[i]);
	for (i = 0; i < OVL_COUNT; i++)
		mtk_release_layer_fence(PRIMARY, i);
	mtk_release_layer_fence(PRIMARY, mtk_fence_get_output_timeline_id());
	if (mgr.present)
		mtk_release_present_fence(PRIMARY, mgr.present, ktime_get());
	mtk_drm_session_destroy(mgr.dev, &s);
	mgr.session = false;
	mgr.present = 0;
	mgr.limit = OVL_COUNT;
}

/* Route the whole stack through GLES when direct composition isn't
 * possible. The framebuffer target then occupies OVL0 layer zero.
 */
static int query_layers(void __user *arg, bool compat)
{
	struct rule {
		s32 mode[2], count[2], head[2], tail[2], hrt, res, weight,
			index, active[2];
	} r;
	u64 ptr = 0;
	void __user *data = arg + (compat ? 8 : 16);
	u32 stride = compat ? 56 : 60;
	int i;
	bool gpu = false;
	if (copy_from_user(&r, data, sizeof(r)) ||
	    copy_from_user(&ptr, arg, compat ? 4 : 8))
		return -EFAULT;
	if (r.count[0] < 0 || r.count[0] > 128 || r.count[1])
		return -EINVAL;
	gpu = r.count[0] > mgr.limit || r.head[0] >= 0;
	for (i = 0; i < r.count[0]; i++) {
		u32 layer[15] = {};
		bool premul;
		int off = compat ? 2 : 3;
		if (copy_from_user(layer, u64_to_user_ptr(ptr) + stride * i,
				   stride))
			return -EFAULT;
		if (!fourcc(layer[1], &premul) ||
		    layer[off + 2] != layer[off + 7] ||
		    layer[off + 3] != layer[off + 8] || layer[off + 11] & 255)
			gpu = true;
	}
	for (i = 0; i < r.count[0]; i++) {
		u32 __user *p = u64_to_user_ptr(ptr + stride * i);
		if (put_user(gpu ? 0 : i, p) ||
		    put_user(-1, p + (compat ? 6 : 7)))
			return -EFAULT;
	}
	r.head[0] = gpu ? 0 : -1;
	r.tail[0] = gpu ? r.count[0] - 1 : -1;
	r.hrt = r.index = r.weight = 0;
	r.res = -1;
	return copy_to_user(data, &r, sizeof(r)) ? -EFAULT : 0;
}

static int wait_vsync(struct drm_crtc *crtc, void __user *arg, u32 fps)
{
	struct vsync_info v = {};
	ktime_t ts;
	long ret;
	if (get_user(v.sid, (u32 __user *)arg))
		return -EFAULT;
	if (v.sid != PRIMARY)
		return -EINVAL;
	ret = drm_crtc_vblank_get(crtc);
	if (ret)
		return ret;
	v.count = drm_crtc_vblank_count(crtc);
	ret = wait_event_interruptible_timeout(
		*drm_crtc_vblank_waitqueue(crtc),
		drm_crtc_vblank_count(crtc) != v.count, HZ / 5);
	v.count = drm_crtc_vblank_count_and_time(crtc, &ts);
	drm_crtc_vblank_put(crtc);
	if (ret <= 0)
		return ret ?: -ETIMEDOUT;
	v.ts = ktime_to_ns(ts);
	v.fps = fps;
	return copy_to_user(arg, &v, sizeof(v)) ? -EFAULT : 0;
}

/* 4.19 encoded FRAME_CONFIG using sizeof(session_output_config).
 * WAIT_ALL_JOBS_DONE and WAIT_DISP_SELF_REFRESH encode a single u32.
 */
#define LEGACY(n, size) _IOC(_IOC_WRITE, 'O', n, size)
#define MULTI _IOC(_IOC_READ, 'O', 231, 36)
static int dispatch(unsigned int cmd, void __user *arg, bool compat)
{
	struct mtk_drm_private *priv = mgr.dev->dev_private;
	struct drm_crtc *crtc = priv->crtc[0];
	struct mtk_drm_crtc *mc;
	struct drm_mtk_session session = {};
	struct drm_display_mode mode;
	u32 v[39] = {}, fps, size = _IOC_SIZE(cmd);
	int i, ret;
	if (_IOC_TYPE(cmd) == 'x') {
		/* Legacy AAL, gamma, CCORR and PQ controls. */
		switch (_IOC_NR(cmd)) {
		case 15 ... 19:
		case 23 ... 24:
		case 60 ... 61:
		case 63 ... 76:
		case 100 ... 102:
		case 110 ... 112:
			return 0;
		default:
			return -ENOTTY;
		}
	}
	if (!crtc)
		return -ENODEV;
	mc = to_mtk_crtc(crtc);
	switch (cmd) {
	case LEGACY(204, 36):
	case LEGACY(205, 36):
		return prepare(arg, _IOC_NR(cmd) == 205);
	case LEGACY(217, 12):
		return present_fence(crtc, arg);
	case LEGACY(206, 1728):
	case LEGACY(206, 1428):
		if (compat != (size == 1428))
			return -EINVAL;
		return frame_ioctl(crtc, arg, compat, false);
	case LEGACY(221, 88):
	case LEGACY(221, 64):
		if (compat != (size == 64))
			return -EINVAL;
		return frame_ioctl(crtc, arg, compat, true);
	case LEGACY(222, 72):
	case LEGACY(222, 64):
		if (compat != (size == 64))
			return -EINVAL;
		return query_layers(arg, compat);
	case LEGACY(219, 156):
		v[2] = OVL_COUNT;
		v[3] = BIT(3); /* FENCE_WAIT */
		v[4] = 1;
		goto reply;
	case LEGACY(203, 36):
	case LEGACY(218, 4):
	case LEGACY(220, 16):
	case LEGACY(223, 8):
	case LEGACY(225, 4):
	case LEGACY(226, 4):
	case LEGACY(229, 4):
	case LEGACY(230, 4):
		return 0;
	case LEGACY(227, 4):
	case LEGACY(228, 4):
		/* No self-refresh or dynamic FPS events. Avoid a hot polling loop. */
		return msleep_interruptible(250) ? -ERESTARTSYS : 0;
	}
	if (!selene_fbdev_ready())
		return -EAGAIN;
	drm_modeset_lock(&crtc->mutex, NULL);
	mode = crtc->state->mode;
	drm_modeset_unlock(&crtc->mutex);
	fps = drm_mode_vrefresh(&mode);
	switch (cmd) {
	case LEGACY(201, 36):
	case LEGACY(202, 36):
	case LEGACY(209, 36):
	case LEGACY(210, 36):
	case LEGACY(211, 36):
	case LEGACY(212, 36):
		if (copy_from_user(v, arg, size))
			return -EFAULT;
		if (cmd == LEGACY(201, 36)) {
			if (v[0] != MTK_SESSION_PRIMARY || v[1])
				return -EOPNOTSUPP;
			session.type = MTK_SESSION_PRIMARY;
			ret = mtk_drm_session_create(mgr.dev, &session);
			if (ret)
				return ret;
			mgr.session = true;
			v[3] = session.session_id;
			if (!mtk_fence_get_layer_info(PRIMARY, 0)) {
				destroy_session();
				return -ENOMEM;
			}
		} else if (v[3] != PRIMARY || !mgr.session)
			return -EINVAL;
		if (cmd == LEGACY(202, 36)) {
			destroy_session();
			return 0;
		}
		if (cmd == LEGACY(209, 36) && v[2] != 1)
			return -EOPNOTSUPP;
		if (cmd == LEGACY(211, 36) && v[0] != 1)
			return -EOPNOTSUPP;
		v[0] = v[2] = 1;
		break;
	case LEGACY(207, 88):
	case LEGACY(207, 64):
		if (compat != (size == 64) || !mgr.session)
			return -EINVAL;
		if (copy_from_user(v, arg, size))
			return -EFAULT;
		return v[0] == PRIMARY ? output_buffer(v[compat ? 11 : 14]) :
					 -EINVAL;
	case LEGACY(208, 84):
		if (get_user(v[0], (u32 __user *)arg))
			return -EFAULT;
		if (v[0] != PRIMARY)
			return -EINVAL;
		v[1] = mgr.limit;
		v[2] = 1;
		v[3] = 2;
		v[4] = mode.hdisplay;
		v[5] = mode.vdisplay;
		v[6] = 2;
		v[8] = v[19] = fps * 100;
		v[9] = mode.width_mm ?: 67;
		v[10] = mode.height_mm ?: 150;
		v[11] = mode.width_mm ? v[9] * 1000 : 67716;
		v[12] = mode.height_mm ? v[10] * 1000 : 150480;
		v[14] = v[20] = 1;
		break;
	case LEGACY(213, 24):
		return wait_vsync(crtc, arg, fps);
	case LEGACY(214, 8):
		if (copy_from_user(v, arg, size))
			return -EFAULT;
		if (v[0] != PRIMARY || !v[1] || v[1] > OVL_COUNT)
			return -EINVAL;
		mgr.limit = v[1];
		return 0;
	case LEGACY(215, 4):
		v[0] = fps;
		break;
	case LEGACY(216, 4):
		if (get_user(v[0], (u32 __user *)arg))
			return -EFAULT;
		return v[0] == fps ? 0 : -EOPNOTSUPP;
	case LEGACY(224, 4):
		drm_crtc_wait_one_vblank(crtc);
		return 0;
	case MULTI:
		drm_modeset_lock(&crtc->mutex, NULL);
		v[0] = mc->avail_modes ? min(mc->avail_modes_num, 2U) : 0;
		if (!v[0])
			v[0] = 1;
		for (i = 0; i < v[0]; i++) {
			struct drm_display_mode *m =
				mc->avail_modes_num && mc->avail_modes ?
					&mc->avail_modes[i] :
					&mode;
			v[1 + 4 * i] = v[2 + 4 * i] =
				100 * drm_mode_vrefresh(m);
			v[3 + 4 * i] = m->hdisplay;
			v[4 + 4 * i] = m->vdisplay;
		}
		drm_modeset_unlock(&crtc->mutex);
		break;
	default:
		return -ENOTTY;
	}
reply:
	return copy_to_user(arg, v, size) ? -EFAULT : 0;
}

static DECLARE_RWSEM(lifetime);
static unsigned long generation = 1;
static unsigned int users;
static int mgr_open(struct inode *inode, struct file *file)
{
	mutex_lock(&mgr_lock);
	users++;
	file->private_data = (void *)generation;
	mutex_unlock(&mgr_lock);
	return 0;
}
static int mgr_close(struct inode *inode, struct file *file)
{
	mutex_lock(&mgr_lock);
	if ((unsigned long)file->private_data == generation && !--users)
		destroy_session();
	mutex_unlock(&mgr_lock);
	return 0;
}
static long mgr_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	bool compat = in_compat_syscall();
	bool locked = cmd != LEGACY(213, 24) && cmd != LEGACY(227, 4) &&
		      cmd != LEGACY(228, 4);
	long ret = -ENODEV;
	down_read(&lifetime);
	if (locked)
		mutex_lock(&mgr_lock);
	if (mgr.dev && (unsigned long)file->private_data == generation)
		ret = dispatch(cmd,
			       compat ? compat_ptr(arg) : (void __user *)arg,
			       compat);
	if (locked)
		mutex_unlock(&mgr_lock);
	up_read(&lifetime);
	return ret;
}
static const struct file_operations ops = {
	.owner = THIS_MODULE,
	.open = mgr_open,
	.release = mgr_close,
	.unlocked_ioctl = mgr_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = mgr_ioctl,
#endif
};
static struct miscdevice misc = { .minor = MISC_DYNAMIC_MINOR,
				  .name = "mtk_disp_mgr",
				  .fops = &ops };

void selene_disp_register(struct drm_device *dev)
{
	int ret;
	down_write(&lifetime);
	mgr.dev = dev;
	mgr.limit = OVL_COUNT;
	ret = misc_register(&misc);
	if (ret) {
		mgr.dev = NULL;
		dev_err(dev->dev, "mtk_disp_mgr register failed %d\n", ret);
	}
	up_write(&lifetime);
}
void selene_disp_unregister(struct drm_device *dev)
{
	down_write(&lifetime);
	if (dev && mgr.dev == dev) {
		misc_deregister(&misc);
		mutex_lock(&mgr_lock);
		destroy_session();
		generation++;
		users = 0;
		mgr.dev = NULL;
		mutex_unlock(&mgr_lock);
	}
	up_write(&lifetime);
}
