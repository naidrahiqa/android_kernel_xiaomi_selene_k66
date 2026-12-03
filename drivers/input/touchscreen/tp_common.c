// SPDX-License-Identifier: GPL-2.0
/*
 * Xiaomi tp_common helper: creates /sys/touchpanel and lets touch drivers
 * register their double_tap / capacitive_keys / reversed_keys attributes.
 * Ported from the 4.19 l24 tree; built as a module on 6.6.
 */
#include <linux/init.h>
#include <linux/module.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/input/tp_common.h>

bool capacitive_keys_enabled;
EXPORT_SYMBOL_GPL(capacitive_keys_enabled);
struct kobject *touchpanel_kobj;
EXPORT_SYMBOL_GPL(touchpanel_kobj);

#define TS_ENABLE_FOPS(type)                                                   \
	int tp_common_set_##type##_ops(struct tp_common_ops *ops)              \
	{                                                                      \
		static struct kobj_attribute kattr =                           \
			__ATTR(type, (S_IWUSR | S_IRUGO), NULL, NULL);         \
		kattr.show = ops->show;                                        \
		kattr.store = ops->store;                                      \
		return sysfs_create_file(touchpanel_kobj, &kattr.attr);        \
	}                                                                      \
	EXPORT_SYMBOL_GPL(tp_common_set_##type##_ops)

TS_ENABLE_FOPS(capacitive_keys);
TS_ENABLE_FOPS(double_tap);
TS_ENABLE_FOPS(reversed_keys);

static int __init tp_common_init(void)
{
	touchpanel_kobj = kobject_create_and_add("touchpanel", NULL);
	if (!touchpanel_kobj)
		return -ENOMEM;

	return 0;
}

static void __exit tp_common_exit(void)
{
	kobject_put(touchpanel_kobj);
}

module_init(tp_common_init);
module_exit(tp_common_exit);
MODULE_DESCRIPTION("Xiaomi touchpanel common sysfs helper");
MODULE_LICENSE("GPL");
