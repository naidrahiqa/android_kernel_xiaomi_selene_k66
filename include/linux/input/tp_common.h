/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_INPUT_TP_COMMON_H
#define _LINUX_INPUT_TP_COMMON_H

#include <linux/kobject.h>
#include <linux/types.h>

extern bool capacitive_keys_enabled;
extern struct kobject *touchpanel_kobj;

struct tp_common_ops {
	ssize_t (*show)(struct kobject *kobj, struct kobj_attribute *attr,
			char *buf);
	ssize_t (*store)(struct kobject *kobj, struct kobj_attribute *attr,
			 const char *buf, size_t count);
};

int tp_common_set_capacitive_keys_ops(struct tp_common_ops *ops);
int tp_common_set_double_tap_ops(struct tp_common_ops *ops);
int tp_common_set_reversed_keys_ops(struct tp_common_ops *ops);
/* Unset waits for active callbacks; call before freeing provider state. */
void tp_common_unset_capacitive_keys_ops(struct tp_common_ops *ops);
void tp_common_unset_double_tap_ops(struct tp_common_ops *ops);
void tp_common_unset_reversed_keys_ops(struct tp_common_ops *ops);

#endif /* _LINUX_INPUT_TP_COMMON_H */
