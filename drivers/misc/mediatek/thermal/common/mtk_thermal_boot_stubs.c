// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal stubs for optional providers used by boot-critical Selene drivers
 * in the monolithic profile (MTK_GPU_SUPPORT / connectivity / PPM disabled).
 */

#include <linux/errno.h>
#include <linux/types.h>
#include <gpufreq_v2_legacy.h>
#include <mtk_gpufreq.h>
#include <ppm_v3/mtk_ppm_api.h>

/* GPU DVFS fallbacks: the Mali DDK/gpufreq stack is deferred. */
unsigned int gpufreq_get_cur_freq(enum gpufreq_target target)
{
	GPUFREQ_UNREFERENCED(target);
	return 0;
}

unsigned int gpufreq_get_min_power(enum gpufreq_target target)
{
	GPUFREQ_UNREFERENCED(target);
	return 0;
}

unsigned int gpufreq_get_max_power(enum gpufreq_target target)
{
	GPUFREQ_UNREFERENCED(target);
	return 0;
}

bool mtk_get_gpu_loading(unsigned int *pLoading)
{
	if (pLoading)
		*pLoading = 0;
	return false;
}

/* PPM v3 sys-boost policy is not part of the minimal monolithic profile. */
void mt_ppm_sysboost_set_freq_limit(enum ppm_sysboost_user user,
	unsigned int cluster, int min_freq, int max_freq)
{
}

/* Connectivity WMT thermal sensor is deferred with the connectivity stack. */
int mtk_wcn_cmb_stub_query_ctrl(void)
{
	return -1;
}

/* IRQ dump helper lives in the deferred AEE/hangdet stack. */
void mt_irq_dump_status(unsigned int irq)
{
}
