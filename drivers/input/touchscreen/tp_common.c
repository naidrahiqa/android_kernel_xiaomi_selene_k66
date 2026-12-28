// SPDX-License-Identifier: GPL-2.0
/*
 * Xiaomi tp_common helper: creates /sys/touchpanel and lets touch drivers
 * register their double_tap / capacitive_keys / reversed_keys attributes.
 * Ported from the 4.19 l24 tree; built as a module on 6.6.
 */
#include <linux/init.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/input/tp_common.h>

bool capacitive_keys_enabled;
EXPORT_SYMBOL_GPL(capacitive_keys_enabled);
struct kobject *touchpanel_kobj;
EXPORT_SYMBOL_GPL(touchpanel_kobj);
/* Set by the NT36xxx driver once it bound; read by the FocalTech driver. */
int is_nvt;
EXPORT_SYMBOL_GPL(is_nvt);

static DEFINE_MUTEX(tp_common_lock);

#define TS_ENABLE_FOPS(type)                                                   \
	static struct tp_common_ops *type##_ops;                                \
	static struct kobj_attribute type##_attr =                              \
		__ATTR(type, 0644, NULL, NULL);                                \
	int tp_common_set_##type##_ops(struct tp_common_ops *ops)                \
	{                                                                      \
		int ret = -EBUSY;                                              \
		if (!ops)                                                     \
			return -EINVAL;                                       \
		mutex_lock(&tp_common_lock);                                   \
		if (!type##_ops) {                                             \
			type##_attr.show = ops->show;                          \
			type##_attr.store = ops->store;                        \
			ret = sysfs_create_file(touchpanel_kobj,                \
					&type##_attr.attr);                   \
			if (!ret)                                             \
				type##_ops = ops;                             \
		}                                                              \
		mutex_unlock(&tp_common_lock);                                 \
		return ret;                                                   \
	}                                                                      \
	EXPORT_SYMBOL_GPL(tp_common_set_##type##_ops);                           \
	void tp_common_unset_##type##_ops(struct tp_common_ops *ops)             \
	{                                                                      \
		mutex_lock(&tp_common_lock);                                   \
		if (ops && type##_ops == ops) {                                \
			/* Removal drains active callbacks before owner teardown. */ \
			sysfs_remove_file(touchpanel_kobj, &type##_attr.attr);  \
			type##_ops = NULL;                                    \
			type##_attr.show = NULL;                              \
			type##_attr.store = NULL;                             \
		}                                                              \
		mutex_unlock(&tp_common_lock);                                 \
	}                                                                      \
	EXPORT_SYMBOL_GPL(tp_common_unset_##type##_ops)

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

/* Built-in touch drivers probe at device_initcall, before a plain
 * module_init would create the kobject.
 */
#if IS_BUILTIN(CONFIG_TOUCHSCREEN_TP_COMMON)
subsys_initcall(tp_common_init);
#else
module_init(tp_common_init);
#endif
module_exit(tp_common_exit);
MODULE_DESCRIPTION("Xiaomi touchpanel common sysfs helper");
MODULE_LICENSE("GPL");
