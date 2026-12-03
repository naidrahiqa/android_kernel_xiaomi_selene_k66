/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __MTK_ION_COMPAT_H__
#define __MTK_ION_COMPAT_H__

struct device;

#if IS_ENABLED(CONFIG_DEVICE_MODULES_ION_COMPAT)
/* Device whose IOMMU domain /dev/ion hands out IOVAs from, NULL to drop it */
void mtk_ion_compat_set_iova_dev(struct device *dev);
#else
static inline void mtk_ion_compat_set_iova_dev(struct device *dev)
{
}
#endif

#endif
