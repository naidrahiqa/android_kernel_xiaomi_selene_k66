// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2021 MediaTek Inc.
 */

#include <linux/err.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_graph.h>
#include <linux/string.h>

#include <drm/drm_atomic_helper.h>
#include <drm/drm_crtc_helper.h>
#include <drm/drm_mipi_dsi.h>

#include <drm/drm_panel.h>

#include "mtk_drm_fbdev.h"
#include "mtk_panel_ext.h"

struct _panel_rst_ctx {
	struct drm_panel *panel;
	panel_tch_rst rst_cb;
};

static DEFINE_MUTEX(panel_ext_lock);
static LIST_HEAD(panel_ext_list);
static struct _panel_rst_ctx panel_rst_ctx;
static enum mtk_lcm_version g_lcm_version;

void mtk_panel_init(struct mtk_panel_ctx *ctx)
{
	INIT_LIST_HEAD(&ctx->list);
}

void mtk_panel_add(struct mtk_panel_ctx *ctx)
{
	mutex_lock(&panel_ext_lock);
	list_add_tail(&ctx->list, &panel_ext_list);
	mutex_unlock(&panel_ext_lock);
}

void mtk_panel_remove(struct mtk_panel_ctx *ctx)
{
	mutex_lock(&panel_ext_lock);
	list_del_init(&ctx->list);
	mutex_unlock(&panel_ext_lock);
}
EXPORT_SYMBOL(mtk_panel_remove);

int mtk_panel_attach(struct mtk_panel_ctx *ctx, struct drm_panel *panel)
{
	if (ctx->panel)
		return -EBUSY;

	ctx->panel = panel;

	return 0;
}

int mtk_panel_tch_handle_reg(struct drm_panel *panel)
{
	mutex_lock(&panel_ext_lock);
	if (panel_rst_ctx.panel) {
		mutex_unlock(&panel_ext_lock);
		return -EEXIST;
	}
	panel_rst_ctx.panel = panel;
	mutex_unlock(&panel_ext_lock);

	return 0;
}
EXPORT_SYMBOL(mtk_panel_tch_handle_reg);

void **mtk_panel_tch_handle_init(void)
{
	return (void **)&panel_rst_ctx.rst_cb;
}
EXPORT_SYMBOL(mtk_panel_tch_handle_init);

int mtk_panel_tch_rst(struct drm_panel *panel)
{
	int ret = 0;

	mutex_lock(&panel_ext_lock);
	if (panel_rst_ctx.rst_cb && panel_rst_ctx.panel == panel)
		panel_rst_ctx.rst_cb();
	else
		ret = -EEXIST;
	mutex_unlock(&panel_ext_lock);

	return ret;
}
EXPORT_SYMBOL(mtk_panel_tch_rst);

int mtk_panel_detach(struct mtk_panel_ctx *ctx)
{
	ctx->panel = NULL;

	return 0;
}
EXPORT_SYMBOL(mtk_panel_detach);

int mtk_panel_ext_create(struct device *dev,
			 struct mtk_panel_params *ext_params,
			 struct mtk_panel_funcs *ext_funcs,
			 struct drm_panel *panel)
{
	struct mtk_panel_ctx *ext_ctx;
	struct mtk_panel_ext *ext;

	ext_ctx = devm_kzalloc(dev, sizeof(struct mtk_panel_ctx), GFP_KERNEL);
	if (!ext_ctx)
		return -ENOMEM;

	ext = devm_kzalloc(dev, sizeof(struct mtk_panel_ext), GFP_KERNEL);
	if (!ext)
		return -ENOMEM;

	mtk_panel_init(ext_ctx);
	ext->params = ext_params;
	ext->funcs = ext_funcs;
	ext->is_connected = -1;
	ext_ctx->ext = ext;

	mtk_panel_add(ext_ctx);
	mtk_panel_attach(ext_ctx, panel);
	if (IS_ERR_OR_NULL(ext_funcs->get_lcm_version))
		g_lcm_version = MTK_LEGACY_LCM_DRV;
	else
		g_lcm_version = ext_funcs->get_lcm_version();

	return 0;
}
EXPORT_SYMBOL(mtk_panel_ext_create);

struct mtk_panel_ctx *find_panel_ctx(struct drm_panel *panel)
{
	struct mtk_panel_ctx *ctx;

	mutex_lock(&panel_ext_lock);

	list_for_each_entry(ctx, &panel_ext_list, list) {
		if (ctx->panel == panel) {
			mutex_unlock(&panel_ext_lock);
			return ctx;
		}
	}

	mutex_unlock(&panel_ext_lock);
	return NULL;
}
EXPORT_SYMBOL(find_panel_ctx);

struct mtk_panel_ext *find_panel_ext(struct drm_panel *panel)
{
	struct mtk_panel_ctx *ctx = find_panel_ctx(panel);

	if (ctx)
		return ctx->ext;

	return NULL;
}
EXPORT_SYMBOL(find_panel_ext);

enum mtk_lcm_version mtk_drm_get_lcm_version(void)
{
	return g_lcm_version;
}
EXPORT_SYMBOL(mtk_drm_get_lcm_version);

static struct device_node *mtk_panel_get_chosen(void)
{
	struct device_node *chosen;

	chosen = of_find_node_by_path("/chosen");
	if (!chosen)
		chosen = of_find_node_by_path("/chosen@0");
	return chosen;
}

static const char *mtk_panel_atag_lcmname(struct device_node *chosen,
					  char *buf, size_t buf_len)
{
	const struct tag_videolfb *vfb;
	const char *lcm_str = NULL;
	int size = 0;

	vfb = of_get_property(chosen, "atag,videolfb", &size);
	if (vfb && size > (int)offsetof(struct tag_videolfb, lcmname)) {
		size_t len = min_t(size_t,
				   size - offsetof(struct tag_videolfb, lcmname),
				   buf_len - 1);

		memcpy(buf, vfb->lcmname, len);
		buf[len] = '\0';
		if (buf[0])
			lcm_str = buf;
	}

	if (!lcm_str)
		of_property_read_string(chosen, "atag,videolfb-lcmname",
					&lcm_str);
	return lcm_str;
}

static struct device_node *mtk_panel_match_lcm(struct device_node *dsi_node,
					       const char *lcm_str,
					       const char *lcm_end)
{
	struct device_node *child;

	if (!lcm_str || !*lcm_str)
		return NULL;

	for_each_available_child_of_node(dsi_node, child) {
		const char *key = NULL;
		const char *match;

		if (of_property_read_string(child, "lk-lcm-name", &key) ||
		    !key || !*key)
			continue;
		match = strstr(lcm_str, key);
		if (!match)
			continue;
		if (lcm_end && match + strlen(key) > lcm_end)
			continue;
		return child;
	}
	return NULL;
}

static const char *mtk_panel_boot_lcmname(const char *bootargs, size_t *len)
{
	const char *p = bootargs;
	const char *end;

	if (!bootargs)
		return NULL;
	while ((p = strstr(p, "LCM_name=")) != NULL) {
		if (p == bootargs || p[-1] == ' ' || p[-1] == '\t')
			break;
		p++;
	}
	if (!p)
		return NULL;
	p += strlen("LCM_name=");
	end = p;
	while (*end && *end != ' ' && *end != '\t' && *end != '\n')
		end++;
	*len = end - p;
	return p;
}

/*
 * Single source of truth for which K19A panel LK brought up. The DSI host
 * and every panel driver must agree on this node, otherwise two panel
 * drivers can probe for one DSI host or the host can pick the graph default
 * while all panel drivers reject themselves.
 *
 * Order: ATAG lcmname, then LCM_name= in bootargs, then bootargs as a
 * whole, then the DT graph default endpoint.
 */
struct device_node *mtk_panel_find_lk_node(struct device_node *dsi_node)
{
	struct device_node *chosen, *match, *endpoint, *remote;
	const char *lcm_str, *boot_lcm;
	size_t boot_len = 0;
	char lcm_buf[128];

	if (!dsi_node)
		return NULL;

	chosen = mtk_panel_get_chosen();
	if (chosen) {
		lcm_str = mtk_panel_atag_lcmname(chosen, lcm_buf,
						 sizeof(lcm_buf));
		match = mtk_panel_match_lcm(dsi_node, lcm_str, NULL);
		if (!match &&
		    !of_property_read_string(chosen, "bootargs", &lcm_str) &&
		    lcm_str && *lcm_str) {
			boot_lcm = mtk_panel_boot_lcmname(lcm_str, &boot_len);
			if (boot_lcm && boot_len)
				match = mtk_panel_match_lcm(dsi_node, boot_lcm,
							    boot_lcm + boot_len);
			if (!match)
				match = mtk_panel_match_lcm(dsi_node, lcm_str,
							    NULL);
		}
		of_node_put(chosen);
		if (match)
			return match;
	}

	endpoint = of_graph_get_next_endpoint(dsi_node, NULL);
	if (!endpoint)
		return NULL;
	remote = of_graph_get_remote_port_parent(endpoint);
	of_node_put(endpoint);
	return remote;
}
EXPORT_SYMBOL(mtk_panel_find_lk_node);

bool mtk_panel_is_lk_active(struct device_node *panel_node)
{
	struct device_node *dsi_node, *active;
	bool ret;

	if (!panel_node)
		return false;

	dsi_node = of_get_parent(panel_node);
	if (!dsi_node)
		return false;

	active = mtk_panel_find_lk_node(dsi_node);
	of_node_put(dsi_node);

	ret = active == panel_node;
	of_node_put(active);
	return ret;
}
EXPORT_SYMBOL(mtk_panel_is_lk_active);

bool mtk_panel_lcm_inited_by_lk(void)
{
	struct device_node *chosen;
	u32 inited = 1;
	bool ret = true;

	chosen = mtk_panel_get_chosen();
	if (!chosen)
		return true;

	if (!of_property_read_u32(chosen, "atag,videolfb-islcm_inited",
				  &inited))
		ret = inited != 0;
	of_node_put(chosen);
	return ret;
}
EXPORT_SYMBOL(mtk_panel_lcm_inited_by_lk);

MODULE_AUTHOR("Tai-Hua Tseng <tai-hua.tseng@mediatek.com>");
MODULE_DESCRIPTION("MTK DRM panel infrastructure");
MODULE_LICENSE("GPL v2");
