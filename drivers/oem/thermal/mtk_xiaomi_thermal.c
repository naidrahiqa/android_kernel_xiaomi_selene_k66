// SPDX-License-Identifier: GPL-2.0
#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/cpufreq.h>
#include <linux/ctype.h>
#include <linux/pm_qos.h>
#include "mtk_disp_notify.h"
#include "mtk_xiaomi_thermal.h"

static DEFINE_MUTEX(registration_lock);
static struct device *xiaomi_thermal_dev;
static DEFINE_MUTEX(xiaomi_thermal_lock);
static int switch_mode = -1, temp_state, lighter_event;
static char boost_buf[128], board_sensor_temp[128];

static ssize_t integer_show(struct device *dev, struct device_attribute *attr,
				    char *buf)
{
	int value = !strcmp(attr->attr.name, "sconfig") ? switch_mode :
		!strcmp(attr->attr.name, "temp_state") ? temp_state : lighter_event;
	return sysfs_emit(buf, "%d\n", value);
}

static ssize_t integer_store(struct device *dev, struct device_attribute *attr,
				     const char *buf, size_t count)
{
	int value;

	if (kstrtoint(buf, 10, &value))
		return -EINVAL;
	if (!strcmp(attr->attr.name, "sconfig"))
		switch_mode = value;
	else if (!strcmp(attr->attr.name, "temp_state"))
		temp_state = value;
	else
		lighter_event = value;
	return count;
}

static ssize_t boost_show(struct device *dev, struct device_attribute *attr,
				  char *buf)
{
	return sysfs_emit(buf, "%s", boost_buf);
}

static ssize_t boost_store(struct device *dev, struct device_attribute *attr,
				   const char *buf, size_t count)
{
	mutex_lock(&xiaomi_thermal_lock);
	strscpy(boost_buf, buf, sizeof(boost_buf));
	mutex_unlock(&xiaomi_thermal_lock);
	return count;
}

static ssize_t board_sensor_show(struct device *dev,
					 struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "VIRTUAL-SENSOR\n");
}

static ssize_t board_sensor_temp_show(struct device *dev,
					      struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s", board_sensor_temp);
}

static ssize_t board_sensor_temp_store(struct device *dev,
					       struct device_attribute *attr,
					       const char *buf, size_t count)
{
	strscpy(board_sensor_temp, buf, sizeof(board_sensor_temp));
	return count;
}

static DEFINE_MUTEX(limits_lock);
static struct freq_qos_request limits[NR_CPUS];

static int policy_event(struct notifier_block *nb, unsigned long event, void *data)
{
	struct cpufreq_policy *policy = data;
	struct freq_qos_request *req;

	if (event != CPUFREQ_REMOVE_POLICY)
		return NOTIFY_DONE;

	mutex_lock(&limits_lock);
	req = &limits[cpumask_first(policy->related_cpus)];
	if (freq_qos_request_active(req))
		freq_qos_remove_request(req);
	mutex_unlock(&limits_lock);
	return NOTIFY_OK;
}

static struct notifier_block policy_nb = { .notifier_call = policy_event };

/* Preserve the read/write command file ABI from the 4.19 driver. */
static ssize_t cpu_limits_show(struct device *dev, struct device_attribute *attr,
			       char *buf)
{
	return 0;
}

static ssize_t cpu_limits_store(struct device *dev, struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct cpufreq_policy *policy;
	struct freq_qos_request *req;
	unsigned int cpu, khz;
	int ret, n = 0;

	if (sscanf(buf, "cpu%8u %9u%n", &cpu, &khz, &n) != 2)
		return -EINVAL;
	while (n < count && isspace(buf[n]))
		n++;
	if (n != count || cpu >= nr_cpu_ids || !cpu_possible(cpu) || !khz)
		return -EINVAL;

	/* One cap per shared frequency policy. Serialize lookup with removal. */
	mutex_lock(&limits_lock);
	policy = cpufreq_cpu_get(cpu);
	if (!policy) {
		ret = -ENODEV;
		goto unlock;
	}
	if (khz > policy->cpuinfo.max_freq) {
		ret = -ERANGE;
		goto put;
	}
	req = &limits[cpumask_first(policy->related_cpus)];
	if (freq_qos_request_active(req))
		ret = freq_qos_update_request(req, khz);
	else
		ret = freq_qos_add_request(&policy->constraints, req,
					   FREQ_QOS_MAX, khz);
put:
	cpufreq_cpu_put(policy);
unlock:
	mutex_unlock(&limits_lock);
	if (ret < 0)
		return ret;
	return count;
}

static int screen_on;

static ssize_t screen_state_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", READ_ONCE(screen_on));
}

#if IS_REACHABLE(CONFIG_DEVICE_MODULES_DRM_MEDIATEK)
static int screen_event(struct notifier_block *nb, unsigned long event, void *data)
{
	int blank;

	if (!data)
		return NOTIFY_DONE;
	blank = *(int *)data;
	if (event == MTK_DISP_EARLY_EVENT_BLANK && blank == MTK_DISP_BLANK_POWERDOWN)
		WRITE_ONCE(screen_on, 0);
	else if (event == MTK_DISP_EVENT_BLANK && blank == MTK_DISP_BLANK_UNBLANK)
		WRITE_ONCE(screen_on, 1);
	else
		return NOTIFY_DONE;
	sysfs_notify(&xiaomi_thermal_dev->kobj, NULL, "screen_state");
	return NOTIFY_OK;
}

static struct notifier_block screen_nb = { .notifier_call = screen_event };
#endif

static DEVICE_ATTR(sconfig, 0664, integer_show, integer_store);
static DEVICE_ATTR(boost, 0644, boost_show, boost_store);
static DEVICE_ATTR(temp_state, 0664, integer_show, integer_store);
static DEVICE_ATTR(lighter_event, 0664, integer_show, integer_store);
static DEVICE_ATTR(cpu_limits, 0664, cpu_limits_show, cpu_limits_store);
static DEVICE_ATTR_RO(screen_state);
static DEVICE_ATTR(board_sensor, 0444, board_sensor_show, NULL);
static DEVICE_ATTR(board_sensor_temp, 0664, board_sensor_temp_show,
			   board_sensor_temp_store);

static struct attribute *xiaomi_thermal_attrs[] = {
	&dev_attr_sconfig.attr, &dev_attr_boost.attr,
	&dev_attr_temp_state.attr, &dev_attr_lighter_event.attr,
	&dev_attr_screen_state.attr, &dev_attr_cpu_limits.attr, &dev_attr_board_sensor.attr,
	&dev_attr_board_sensor_temp.attr, NULL,
};
ATTRIBUTE_GROUPS(xiaomi_thermal);

int mtk_xiaomi_thermal_init(const struct class *cls)
{
	int ret = 0;

	mutex_lock(&registration_lock);
	if (xiaomi_thermal_dev)
		goto out;
	ret = cpufreq_register_notifier(&policy_nb, CPUFREQ_POLICY_NOTIFIER);
	if (ret)
		goto out;
	xiaomi_thermal_dev = device_create_with_groups(cls, NULL, 0, NULL,
						      xiaomi_thermal_groups, "thermal_message");
	if (IS_ERR(xiaomi_thermal_dev)) {
		ret = PTR_ERR(xiaomi_thermal_dev);
		xiaomi_thermal_dev = NULL;
		cpufreq_unregister_notifier(&policy_nb, CPUFREQ_POLICY_NOTIFIER);
		goto out;
	}
#if IS_REACHABLE(CONFIG_DEVICE_MODULES_DRM_MEDIATEK)
	ret = mtk_disp_notifier_register("xiaomi_thermal", &screen_nb);
#endif
out:
	mutex_unlock(&registration_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mtk_xiaomi_thermal_init);

void mtk_xiaomi_thermal_exit(void)
{
	int cpu;

	mutex_lock(&registration_lock);
	if (!xiaomi_thermal_dev)
		goto out;
#if IS_REACHABLE(CONFIG_DEVICE_MODULES_DRM_MEDIATEK)
	mtk_disp_notifier_unregister(&screen_nb);
#endif
	device_unregister(xiaomi_thermal_dev);
	xiaomi_thermal_dev = NULL;
	mutex_lock(&limits_lock);
	for_each_possible_cpu(cpu)
		if (freq_qos_request_active(&limits[cpu]))
			freq_qos_remove_request(&limits[cpu]);
	mutex_unlock(&limits_lock);
	cpufreq_unregister_notifier(&policy_nb, CPUFREQ_POLICY_NOTIFIER);
out:
	mutex_unlock(&registration_lock);
}
EXPORT_SYMBOL_GPL(mtk_xiaomi_thermal_exit);

MODULE_LICENSE("GPL");
