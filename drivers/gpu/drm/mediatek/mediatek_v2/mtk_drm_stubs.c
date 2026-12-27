// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal fallbacks for optional providers referenced by the monolithic
 * Selene DRM mediatek v2 image (MML, AOD SCP, mmdvfs, mtk dmabuf heaps and
 * clkbuf are not part of the initial boot-critical built-in set).
 */

#include <linux/dma-buf.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/seq_file.h>
#include <linux/types.h>
#include <linux/platform_device.h>

#include "mtk-mml-drm-adaptor.h"
#include "mtk-mml-driver.h"

#if !IS_ENABLED(CONFIG_MTK_MML) && !IS_ENABLED(CONFIG_MTK_MML_LEGACY)
int mml_drm_get_hw_caps(u32 *mode_caps, u32 *pq_caps)
{
	if (mode_caps)
		*mode_caps = 0;
	if (pq_caps)
		*pq_caps = 0;
	return -ENODEV;
}

bool mml_drm_query_hw_support(const struct mml_frame_info *info)
{
	return false;
}

enum mml_mode mml_drm_query_cap(struct mml_drm_ctx *dctx,
	struct mml_frame_info *info)
{
	return MML_MODE_NOT_SUPPORT;
}

int mml_drm_query_multi_layer(struct mml_drm_ctx *dctx,
	struct mml_frame_info *infos, u32 cnt, u32 duration_us)
{
	return 0;
}

struct mml_drm_ctx *mml_drm_get_context(struct platform_device *pdev,
	struct mml_drm_param *disp)
{
	return ERR_PTR(-ENODEV);
}

bool mml_drm_ctx_idle(struct mml_drm_ctx *dctx)
{
	return true;
}

void mml_drm_put_context(struct mml_drm_ctx *dctx)
{
}

void mml_drm_kick_done(struct mml_drm_ctx *dctx)
{
}

void mml_drm_set_panel_pixel(struct mml_drm_ctx *dctx, u32 panel_width,
	u32 panel_height)
{
}

s32 mml_drm_racing_config_sync(struct mml_drm_ctx *dctx, struct cmdq_pkt *pkt)
{
	return -EOPNOTSUPP;
}

s32 mml_drm_racing_stop_sync(struct mml_drm_ctx *dctx, struct cmdq_pkt *pkt)
{
	return -EOPNOTSUPP;
}

void mml_drm_split_info(struct mml_submit *submit, struct mml_submit *submit_pq)
{
}

s32 mml_drm_submit(struct mml_drm_ctx *dctx, struct mml_submit *submit,
	void *cb_param)
{
	return -EOPNOTSUPP;
}

s32 mml_drm_stop(struct mml_drm_ctx *dctx, struct mml_submit *submit, bool force)
{
	return -EOPNOTSUPP;
}

void mml_drm_submit_timeout(void)
{
}

struct platform_device *mml_get_plat_device(struct platform_device *pdev)
{
	return NULL;
}
#endif

#if !IS_ENABLED(CONFIG_MTK_CLKBUF_CTRL)
int clkbuf_xo_ctrl(char *cmd, int xo_id, u32 input)
{
	return 0;
}
#endif

#if !IS_ENABLED(CONFIG_MTK_MMDVFS)
void mmdvfs_debug_status_dump(struct seq_file *file)
{
}
#endif

#if !IS_ENABLED(CONFIG_DRM_MEDIATEK_PANEL)
__weak int mtk_drm_gateic_set_backlight(unsigned int level, char func)
{
	return 0;
}
#endif

#if !IS_ENABLED(CONFIG_RT4831A_I2C)
__weak int _gate_ic_backlight_set(unsigned int brightness)
{
	return 0;
}
#endif

#if !IS_ENABLED(CONFIG_DEVICE_MODULES_DMABUF_HEAPS_SYSTEM)
int dma_buf_get_gid(struct dma_buf *dmabuf)
{
	return -EOPNOTSUPP;
}
#endif

#if !IS_ENABLED(CONFIG_MTK_TINYSYS_SCP_SUPPORT)
#include "scp.h"

struct mtk_ipi_device scp_ipidev;

int mtk_ipi_register(struct mtk_ipi_device *ipidev, int ipi_id,
	mbox_pin_cb_t cb, void *prdata, void *msg)
{
	return -ENODEV;
}

int mtk_ipi_send(struct mtk_ipi_device *ipidev, int ipi_id, int opt,
	void *data, int len, int timeout)
{
	return -ENODEV;
}

phys_addr_t scp_get_reserve_mem_phys(enum scp_reserve_mem_id_t id)
{
	return 0;
}

phys_addr_t scp_get_reserve_mem_virt(enum scp_reserve_mem_id_t id)
{
	return 0;
}

phys_addr_t scp_get_reserve_mem_size(enum scp_reserve_mem_id_t id)
{
	return 0;
}
#endif
