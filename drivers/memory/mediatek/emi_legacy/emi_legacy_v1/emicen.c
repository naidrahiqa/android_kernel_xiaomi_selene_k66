// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2019 MediaTek Inc.
 * Author: Sagy Shih <sagy.shih@mediatek.com>
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/device.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/printk.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <linux/arm-smccc.h>
#include <linux/soc/mediatek/mtk_sip_svc.h>
#include <soc/mediatek/emi.h>

#define EMICEN_MAX_RK_CNT	4

DEFINE_SPINLOCK(emidbg_lock);
static struct platform_device *emicen_pdev;

struct emicen_dev_t {
	unsigned int emi_cen_cnt;
	unsigned int ch_cnt;
	unsigned int rk_cnt;
	unsigned long long *rk_size;
	void __iomem **emi_cen_base;
	void __iomem **emi_chn_base;
};

/*
 * mtk_emicen_get_ch_cnt - get the channel count
 *
 * Returns the channel count
 */
unsigned int mtk_emicen_get_ch_cnt(void)
{
	struct emicen_dev_t *emicen_dev_ptr;

	if (!emicen_pdev)
		return 0;

	emicen_dev_ptr =
		(struct emicen_dev_t *)platform_get_drvdata(emicen_pdev);

	return emicen_dev_ptr->ch_cnt;
}
EXPORT_SYMBOL(mtk_emicen_get_ch_cnt);

/*
 * mtk_emicen_get_rk_cnt - get the rank count
 *
 * Returns the rank count
 */
unsigned int mtk_emicen_get_rk_cnt(void)
{
	struct emicen_dev_t *emicen_dev_ptr;

	if (!emicen_pdev)
		return 0;

	emicen_dev_ptr =
		(struct emicen_dev_t *)platform_get_drvdata(emicen_pdev);

	return emicen_dev_ptr->rk_cnt;
}
EXPORT_SYMBOL(mtk_emicen_get_rk_cnt);

/*
 * mtk_emicen_get_rk_size - get the rank size of target rank
 * @rk_id:	the id of target rank
 *
 * Returns the rank size of target rank
 */
unsigned long long mtk_emicen_get_rk_size(unsigned int rk_id)
{
	struct emicen_dev_t *emicen_dev_ptr;

	if (!emicen_pdev)
		return 0;

	emicen_dev_ptr =
		(struct emicen_dev_t *)platform_get_drvdata(emicen_pdev);

	if (rk_id < emicen_dev_ptr->rk_cnt)
		return emicen_dev_ptr->rk_size[rk_id];

	return 0;
}
EXPORT_SYMBOL(mtk_emicen_get_rk_size);

/*
 * mtk_emidbg_dump - dump emi full status to atf log
 *
 */
void mtk_emidbg_dump(void)
{
	unsigned long spinlock_save_flags;
	struct arm_smccc_res smc_res;

	spin_lock_irqsave(&emidbg_lock, spinlock_save_flags);

	arm_smccc_smc(MTK_SIP_EMIMPU_CONTROL, MTK_EMIDBG_DUMP,
		0, 0, 0, 0, 0, 0, &smc_res);
	while ((long)smc_res.a0 > 0) {
		arm_smccc_smc(MTK_SIP_EMIMPU_CONTROL, MTK_EMIDBG_MSG,
		0, 0, 0, 0, 0, 0, &smc_res);

		pr_info("%s: %d, 0x%x, 0x%x, 0x%x\n", __func__,
			(int)smc_res.a0,
			(unsigned int)smc_res.a1,
			(unsigned int)smc_res.a2,
			(unsigned int)smc_res.a3);
	}

	spin_unlock_irqrestore(&emidbg_lock, spinlock_save_flags);
}
EXPORT_SYMBOL(mtk_emidbg_dump);

/*
 * LKs older than this driver (selene's, for one) do not fill in ch_cnt,
 * rk_cnt and rk_size here. They publish the DRAM layout only as the legacy
 * emi_info,* properties of the "mediatek,emi" node, which is what the 4.19
 * emi_ctrl driver read. emi_info,rank_size counts 128 MB units.
 */
static int emicen_legacy_info_init(struct platform_device *pdev,
	struct emicen_dev_t *emicen_dev_ptr)
{
	struct device_node *emi_node;
	unsigned int i, size;
	int ret;

	emi_node = of_find_compatible_node(NULL, NULL, "mediatek,emi");
	if (!emi_node)
		return -ENODEV;

	ret = of_property_read_u32(emi_node,
		"emi_info,ch_num", &(emicen_dev_ptr->ch_cnt));
	if (!ret)
		ret = of_property_read_u32(emi_node,
			"emi_info,rk_num", &(emicen_dev_ptr->rk_cnt));
	if (!ret && (!emicen_dev_ptr->ch_cnt ||
		     !emicen_dev_ptr->rk_cnt ||
		     emicen_dev_ptr->rk_cnt > EMICEN_MAX_RK_CNT))
		ret = -EINVAL;
	if (ret)
		goto out;

	emicen_dev_ptr->rk_size = devm_kcalloc(&pdev->dev,
		emicen_dev_ptr->rk_cnt, sizeof(unsigned long long),
		GFP_KERNEL);
	if (!(emicen_dev_ptr->rk_size)) {
		ret = -ENOMEM;
		goto out;
	}
	for (i = 0; i < emicen_dev_ptr->rk_cnt; i++) {
		ret = of_property_read_u32_index(emi_node,
			"emi_info,rank_size", i, &size);
		if (ret)
			goto out;
		emicen_dev_ptr->rk_size[i] = (unsigned long long)size << 27;
	}

	pr_info("%s: using the legacy emi_info from the LK\n", __func__);
out:
	of_node_put(emi_node);
	return ret;
}

static int emicen_probe(struct platform_device *pdev)
{
	struct device_node *emicen_node = pdev->dev.of_node;
	struct device_node *emichn_node;
	struct emicen_dev_t *emicen_dev_ptr;
	unsigned int i;
	int chn_banks;
	int ret;

	pr_info("%s: module probe.\n", __func__);
	emicen_dev_ptr = devm_kzalloc(&pdev->dev,
		sizeof(struct emicen_dev_t), GFP_KERNEL);
	if (!emicen_dev_ptr)
		return -ENOMEM;

	ret = of_property_read_u32(emicen_node,
		"ch_cnt", &(emicen_dev_ptr->ch_cnt));
	if (ret) {
		ret = emicen_legacy_info_init(pdev, emicen_dev_ptr);
		if (ret) {
			pr_info("%s: get ch_cnt fail\n", __func__);
			return ret == -ENOMEM ? ret : -EINVAL;
		}
	} else {
		ret = of_property_read_u32(emicen_node,
			"rk_cnt", &(emicen_dev_ptr->rk_cnt));
		if (ret) {
			pr_info("%s: get rk_cnt fail\n", __func__);
			return -EINVAL;
		}
		if (!emicen_dev_ptr->rk_cnt ||
		    emicen_dev_ptr->rk_cnt > EMICEN_MAX_RK_CNT) {
			pr_info("%s: bad rk_cnt %u\n", __func__,
				emicen_dev_ptr->rk_cnt);
			return -EINVAL;
		}

		emicen_dev_ptr->rk_size = devm_kmalloc_array(&pdev->dev,
			emicen_dev_ptr->rk_cnt, sizeof(unsigned long long),
			GFP_KERNEL);
		if (!(emicen_dev_ptr->rk_size))
			return -ENOMEM;
		ret = of_property_read_u64_array(emicen_node,
			"rk_size", emicen_dev_ptr->rk_size,
			emicen_dev_ptr->rk_cnt);
		if (ret) {
			pr_info("%s: get rk_size fail\n", __func__);
			return -EINVAL;
		}
	}

	pr_info("%s: %s(%d), %s(%d)\n", __func__,
		"ch_cnt", emicen_dev_ptr->ch_cnt,
		"rk_cnt", emicen_dev_ptr->rk_cnt);

	for (i = 0; i < emicen_dev_ptr->rk_cnt; i++)
		pr_info("%s: rk_size%d(0x%llx)\n", __func__,
			i, emicen_dev_ptr->rk_size[i]);

	ret = of_property_count_elems_of_size(
		emicen_node, "reg", sizeof(unsigned int) * 4);
	if (ret <= 0) {
		pr_info("%s: get emi_cen_cnt fail\n", __func__);
		return -EINVAL;
	}
	emicen_dev_ptr->emi_cen_cnt = (unsigned int)ret;
	emicen_dev_ptr->emi_cen_base = devm_kmalloc_array(&pdev->dev,
		emicen_dev_ptr->emi_cen_cnt, sizeof(phys_addr_t), GFP_KERNEL);
	if (!(emicen_dev_ptr->emi_cen_base))
		return -ENOMEM;
	for (i = 0; i < emicen_dev_ptr->emi_cen_cnt; i++) {
		emicen_dev_ptr->emi_cen_base[i] =
			devm_of_iomap(&pdev->dev, emicen_node, i, NULL);
		if (IS_ERR(emicen_dev_ptr->emi_cen_base[i])) {
			pr_info("%s: unable to map EMI%d CEN base\n",
				__func__, i);
			return PTR_ERR(emicen_dev_ptr->emi_cen_base[i]);
		}
	}

	emichn_node = of_parse_phandle(emicen_node, "mediatek,emi-reg", 0);
	if (!emichn_node) {
		pr_info("%s: get mediatek,emi-reg fail\n", __func__);
		return -EINVAL;
	}
	chn_banks = of_address_count(emichn_node);
	if (chn_banks < (int)emicen_dev_ptr->ch_cnt) {
		pr_info("%s: ch_cnt %u exceeds %d channel banks\n", __func__,
			emicen_dev_ptr->ch_cnt, chn_banks);
		ret = -EINVAL;
		goto out_put;
	}

	emicen_dev_ptr->emi_chn_base = devm_kmalloc_array(&pdev->dev,
		emicen_dev_ptr->ch_cnt, sizeof(phys_addr_t), GFP_KERNEL);
	if (!(emicen_dev_ptr->emi_chn_base)) {
		ret = -ENOMEM;
		goto out_put;
	}
	for (i = 0; i < emicen_dev_ptr->ch_cnt; i++) {
		emicen_dev_ptr->emi_chn_base[i] =
			devm_of_iomap(&pdev->dev, emichn_node, i, NULL);
		if (IS_ERR(emicen_dev_ptr->emi_chn_base[i])) {
			pr_info("%s: unable to map EMI%d channel base\n",
				__func__, i);
			ret = PTR_ERR(emicen_dev_ptr->emi_chn_base[i]);
			goto out_put;
		}
	}

	platform_set_drvdata(pdev, emicen_dev_ptr);
	emicen_pdev = pdev;
	ret = 0;

out_put:
	of_node_put(emichn_node);
	return ret;
}

static int emicen_remove(struct platform_device *dev)
{
	emicen_pdev = NULL;
	return 0;
}

static const struct of_device_id emicen_of_ids[] = {
	{.compatible = "mediatek,common-emicen",},
	{}
};

static struct platform_driver emicen_drv = {
	.probe = emicen_probe,
	.remove = emicen_remove,
	.driver = {
		.name = "emicen_drv",
		.owner = THIS_MODULE,
		.of_match_table = emicen_of_ids,
	},
};

static int __init emicen_drv_init(void)
{
	int ret;

	ret = platform_driver_register(&emicen_drv);
	if (ret) {
		pr_info("%s: init fail, ret 0x%x\n", __func__, ret);
		return ret;
	}

	return ret;
}

static void __exit emicen_drv_exit(void)
{
	platform_driver_unregister(&emicen_drv);
}

module_init(emicen_drv_init);
module_exit(emicen_drv_exit);

MODULE_DESCRIPTION("MediaTek EMICEN Driver v0.1");
MODULE_LICENSE("GPL");

