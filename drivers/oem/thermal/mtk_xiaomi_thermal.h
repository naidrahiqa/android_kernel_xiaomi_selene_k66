/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __MTK_XIAOMI_THERMAL_H
#define __MTK_XIAOMI_THERMAL_H
struct class;

#if IS_ENABLED(CONFIG_MATCH_XIAOMI)
int mtk_xiaomi_thermal_init(const struct class *cls);
void mtk_xiaomi_thermal_exit(void);
#else
static inline int mtk_xiaomi_thermal_init(const struct class *cls) { return 0; }
static inline void mtk_xiaomi_thermal_exit(void) { }
#endif
#endif
