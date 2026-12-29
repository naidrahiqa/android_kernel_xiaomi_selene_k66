/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MTK_DISP_MGR_COMPAT_H
#define MTK_DISP_MGR_COMPAT_H
struct drm_device;
void selene_disp_register(struct drm_device *drm);
void selene_disp_unregister(struct drm_device *drm);
bool selene_fbdev_ready(void);
#endif
