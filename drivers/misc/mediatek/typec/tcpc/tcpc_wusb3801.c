// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2017 MediaTek Inc.
 * Copyright (C) 2021 XiaoMi, Inc.
 *
 * Mediatek wusb3801 Type-C Port Control Driver
 */

#include <linux/init.h>
#include <linux/module.h>
#include <linux/device.h>
#include <linux/slab.h>
#include <linux/i2c.h>
#include <linux/of_gpio.h>
#include <linux/gpio.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/semaphore.h>
#include <linux/pm_runtime.h>
#include <linux/workqueue.h>
#include <linux/kthread.h>
#include <linux/cpu.h>
#include <linux/version.h>
#include <linux/pm_wakeup.h>
#include <linux/sched/clock.h>
#include <linux/sched/rt.h>
#include <uapi/linux/sched/types.h>
#include <linux/kernel.h>
#include <linux/compiler.h>
#include <linux/mutex.h>
#include <linux/atomic.h>
#include <linux/hrtimer.h>

#include "inc/pd_dbg_info.h"
#include "inc/tcpci.h"
#include "inc/tcpci_timer.h"
#include "inc/tcpci_typec.h"
#include "inc/wusb3801.h"

#if IS_ENABLED(CONFIG_CHARGER_BQ2589X)
#include <linux/power_supply.h>
#include "bq2589x_reg.h"
#endif

#define WUSB3801_DRV_VERSION	"2.0.1_MTK"

#define WUSB3801_IRQ_WAKE_TIME	(1000) /* ms */

struct wusb3801_chip {
	struct i2c_client *client;
	struct device *dev;
	struct semaphore io_lock;
	struct semaphore suspend_lock;
	struct tcpc_desc *tcpc_desc;
	struct tcpc_device *tcpc;
	struct kthread_worker irq_worker;
	struct kthread_work irq_work;
	struct task_struct *irq_worker_task;
	struct wakeup_source *irq_wake_lock;
	struct wakeup_source *i2c_wake_lock;

	atomic_t poll_count;
	struct delayed_work poll_work;
	struct delayed_work first_check_typec_work;

	int irq_gpio;
	uint8_t dev_id;
	uint8_t dev_sub_id;
	int irq;
	int chip_id;
};

#if IS_ENABLED(CONFIG_CHARGER_BQ2589X)
static bool g_irq_3801_flag;
static struct wusb3801_chip *g_3801_chip;
#endif

static int wusb3801_read_device(void *client, u32 reg, int len, void *dst)
{
	struct i2c_client *i2c = (struct i2c_client *)client;
	struct wusb3801_chip *chip = i2c_get_clientdata(i2c);
	int ret = 0, count = 5;

	__pm_stay_awake(chip->i2c_wake_lock);
	down(&chip->suspend_lock);
	while (count) {
		if (len > 1) {
			ret = i2c_smbus_read_i2c_block_data(i2c, reg, len, dst);
			if (ret < 0)
				count--;
			else
				goto out;
		} else {
			ret = i2c_smbus_read_byte_data(i2c, reg);
			if (ret < 0)
				count--;
			else {
				*(u8 *)dst = (u8)ret;
				goto out;
			}
		}
		udelay(100);
	}
out:
	up(&chip->suspend_lock);
	__pm_relax(chip->i2c_wake_lock);
	return ret;
}

static int wusb3801_write_device(void *client, u32 reg, int len, const void *src)
{
	const u8 *data;
	struct i2c_client *i2c = (struct i2c_client *)client;
	struct wusb3801_chip *chip = i2c_get_clientdata(i2c);
	int ret = 0, count = 5;

	__pm_stay_awake(chip->i2c_wake_lock);
	down(&chip->suspend_lock);
	while (count) {
		if (len > 1) {
			ret = i2c_smbus_write_i2c_block_data(i2c,
							     reg, len, src);
			if (ret < 0)
				count--;
			else
				goto out;
		} else {
			data = src;
			ret = i2c_smbus_write_byte_data(i2c, reg, *data);
			if (ret < 0)
				count--;
			else
				goto out;
		}
		udelay(100);
	}
out:
	up(&chip->suspend_lock);
	__pm_relax(chip->i2c_wake_lock);
	return ret;
}

static int wusb3801_reg_read(struct i2c_client *i2c, u8 reg)
{
	struct wusb3801_chip *chip = i2c_get_clientdata(i2c);
	u8 val = 0;
	int ret = 0;

	ret = wusb3801_read_device(chip->client, reg, 1, &val);
	if (ret < 0) {
		dev_err(chip->dev, "wusb3801 reg read fail\n");
		return ret;
	}
	return val;
}

static int wusb3801_reg_write(struct i2c_client *i2c, u8 reg, const u8 data)
{
	struct wusb3801_chip *chip = i2c_get_clientdata(i2c);
	int ret = 0;

	ret = wusb3801_write_device(chip->client, reg, 1, &data);
	if (ret < 0)
		dev_err(chip->dev, "wusb3801 reg write fail\n");
	return ret;
}

static inline int wusb3801_i2c_write8(struct tcpc_device *tcpc, u8 reg,
				      const u8 data)
{
	struct wusb3801_chip *chip = tcpc_get_dev_data(tcpc);

	return wusb3801_reg_write(chip->client, reg, data);
}

static inline int wusb3801_i2c_read8(struct tcpc_device *tcpc, u8 reg)
{
	struct wusb3801_chip *chip = tcpc_get_dev_data(tcpc);

	return wusb3801_reg_read(chip->client, reg);
}


static int first_check_flag;
static void wusb3801_irq_work_handler(struct kthread_work *work)
{
	struct wusb3801_chip *chip =
			container_of(work, struct wusb3801_chip, irq_work);
	int rc;
	int int_sts;
	uint8_t status, type;
	struct tcpc_device *tcpc;

	if (first_check_flag == 0)
		return;

	tcpc = chip->tcpc;
	tcpci_lock_typec(tcpc);

	/* get interrupt */
	rc = wusb3801_i2c_read8(chip->tcpc, WUSB3801_REG_INTERRUPT);
	if (rc < 0) {
		pr_err("%s: failed to read interrupt\n", __func__);
		goto unlock;
	}
	int_sts = rc & WUSB3801_INT_STS_MASK;

	rc = wusb3801_i2c_read8(chip->tcpc, WUSB3801_REG_STATUS);
	if (rc < 0) {
		pr_err("%s: failed to read reg status\n", __func__);
		goto unlock;
	}
	pr_info("%s WUSB3801_REG_STATUS : 0x%02x\n", __func__, rc);
	pr_info("%s: int_sts[0x%02x]\n", __func__, int_sts);

	status = (rc & WUSB3801_ATTACH) ? true : false;
	type = status ? (rc & WUSB3801_TYPE_MASK) : WUSB3801_TYPE_INVALID;
	pr_info("sts[0x%02x], type[0x%02x]\n", status, type);

	if (int_sts & WUSB3801_INT_DETACH) {
		tcpc->typec_attach_new = TYPEC_UNATTACHED;
		tcpci_notify_typec_state(tcpc);
		if (tcpc->typec_attach_old == TYPEC_ATTACHED_SRC) {
			tcpci_source_vbus(tcpc, TCP_VBUS_CTRL_TYPEC,
					  TCPC_VBUS_SOURCE_0V, 0);
		}
		tcpc->typec_attach_old = TYPEC_UNATTACHED;
	}

	if (int_sts & WUSB3801_INT_ATTACH) {
		switch (type) {
		case WUSB3801_TYPE_SNK:
			if (tcpc->typec_attach_new != TYPEC_ATTACHED_SRC) {
				tcpc->typec_attach_new = TYPEC_ATTACHED_SRC;
				tcpci_source_vbus(tcpc, TCP_VBUS_CTRL_TYPEC,
						  TCPC_VBUS_SOURCE_5V, 0);
				tcpci_notify_typec_state(tcpc);
				tcpc->typec_attach_old = TYPEC_ATTACHED_SRC;
			}
			break;
		case WUSB3801_TYPE_SRC:
			if (tcpc->typec_attach_new != TYPEC_ATTACHED_SNK) {
				tcpc->typec_attach_new = TYPEC_ATTACHED_SNK;
				tcpci_notify_typec_state(tcpc);
				tcpc->typec_attach_old = TYPEC_ATTACHED_SNK;
			}
			break;
		default:
			pr_err("%s: Unknown type[0x%02x]\n", __func__, type);
			break;
		}
	}

unlock:
	tcpci_unlock_typec(tcpc);
}

#if IS_ENABLED(CONFIG_CHARGER_BQ2589X)
static void wusb3801_intr_handler_resume(void)
{
	if (g_irq_3801_flag && g_3801_chip) {
		g_irq_3801_flag = false;
		pr_err("%s:ljj  g_irq_3801_flag is true\n", __func__);
		__pm_wakeup_event(g_3801_chip->irq_wake_lock,
				  WUSB3801_IRQ_WAKE_TIME);
		kthread_queue_work(&g_3801_chip->irq_worker,
				   &g_3801_chip->irq_work);
	}
}
#endif

static irqreturn_t wusb3801_intr_handler(int irq, void *data)
{
	struct wusb3801_chip *chip = data;

#if IS_ENABLED(CONFIG_CHARGER_BQ2589X)
	if (bq2589x_get_cdp_status()) {
		pr_err("%s:ljj  bq2589x_get_cdp_status is true,returned!!!\n",
		       __func__);
		g_irq_3801_flag = true;
		g_3801_chip = chip;
		return IRQ_HANDLED;
	}
#endif

	__pm_wakeup_event(chip->irq_wake_lock, WUSB3801_IRQ_WAKE_TIME);
	kthread_queue_work(&chip->irq_worker, &chip->irq_work);

	return IRQ_HANDLED;
}

static int wusb3801_init_alert(struct tcpc_device *tcpc)
{
	struct wusb3801_chip *chip = tcpc_get_dev_data(tcpc);
	int ret;
	char *name;

	name = devm_kasprintf(chip->dev, GFP_KERNEL, "%s-IRQ",
			      chip->tcpc_desc->name);
	if (!name)
		return -ENOMEM;

	pr_info("%s name = %s, gpio = %d\n", __func__,
		chip->tcpc_desc->name, chip->irq_gpio);

	ret = devm_gpio_request(chip->dev, chip->irq_gpio, name);
	if (ret < 0) {
		pr_err("Error: failed to request GPIO%d (ret = %d)\n",
		       chip->irq_gpio, ret);
		goto init_alert_err;
	}

	ret = gpio_direction_input(chip->irq_gpio);
	if (ret < 0) {
		pr_err("Error: failed to set GPIO%d as input pin(ret = %d)\n",
		       chip->irq_gpio, ret);
		goto init_alert_err;
	}

	chip->irq = gpio_to_irq(chip->irq_gpio);
	if (chip->irq <= 0) {
		pr_err("%s gpio to irq fail, chip->irq(%d)\n",
		       __func__, chip->irq);
		goto init_alert_err;
	}

	pr_info("%s : IRQ number = %d\n", __func__, chip->irq);

	kthread_init_worker(&chip->irq_worker);
	chip->irq_worker_task = kthread_run(kthread_worker_fn,
					    &chip->irq_worker,
					    "%s", chip->tcpc_desc->name);
	if (IS_ERR(chip->irq_worker_task)) {
		pr_err("Error: Could not create tcpc task\n");
		chip->irq_worker_task = NULL;
		goto init_alert_err;
	}

	sched_set_fifo(chip->irq_worker_task);
	kthread_init_work(&chip->irq_work, wusb3801_irq_work_handler);

	i2c_smbus_read_byte_data(chip->client, WUSB3801_REG_INTERRUPT);
	ret = i2c_smbus_read_byte_data(chip->client, WUSB3801_REG_TEST_02);
	if (ret >= 0 && (ret & WUSB3801_FORCE_ERR_RCY_MASK)) {
		pr_err("wusb3801 [%s] enter error recovery :0x%x\n",
		       __func__, ret);
		wusb3801_i2c_write8(chip->tcpc, WUSB3801_REG_TEST_02, 0x00);
		wusb3801_i2c_write8(chip->tcpc, WUSB3801_REG_TEST_09, 0x00);
	}

	ret = devm_request_irq(chip->dev, chip->irq, wusb3801_intr_handler,
			       IRQF_TRIGGER_FALLING | IRQF_NO_THREAD |
			       IRQF_NO_SUSPEND, name, chip);
	if (ret < 0) {
		pr_err("Error: failed to request irq%d (gpio = %d, ret = %d)\n",
		       chip->irq, chip->irq_gpio, ret);
		kthread_stop(chip->irq_worker_task);
		chip->irq_worker_task = NULL;
		goto init_alert_err;
	}

	enable_irq_wake(chip->irq);
	return 0;

init_alert_err:
	return -EINVAL;
}

static int wusb3801_alert_status_clear(struct tcpc_device *tcpc, uint32_t mask)
{
	pr_info("%s enter\n", __func__);
	return 0;
}

static int wusb3801_tcpc_init(struct tcpc_device *tcpc, bool sw_reset)
{
	pr_info("%s enter\n", __func__);
	return 0;
}

static int wusb3801_fault_status_clear(struct tcpc_device *tcpc, uint8_t status)
{
	pr_info("%s enter\n", __func__);
	return 0;
}

static int wusb3801_get_alert_mask(struct tcpc_device *tcpc, uint32_t *mask)
{
	pr_info("%s enter\n", __func__);
	if (mask)
		*mask = 0;
	return 0;
}

static int wusb3801_get_alert_status_and_mask(struct tcpc_device *tcpc,
					      uint32_t *alert, uint32_t *mask)
{
	if (alert)
		*alert = 0;
	if (mask)
		*mask = 0;
	return 0;
}

static int wusb3801_get_power_status(struct tcpc_device *tcpc)
{
	pr_info("%s enter\n", __func__);
	return 0;
}

static int wusb3801_get_fault_status(struct tcpc_device *tcpc, uint8_t *status)
{
	pr_info("%s enter\n", __func__);
	if (status)
		*status = 0;
	return 0;
}

static int wusb3801_get_cc(struct tcpc_device *tcpc, int *cc1, int *cc2)
{
	pr_info("%s enter\n", __func__);
	return 0;
}

static int wusb3801_set_cc(struct tcpc_device *tcpc, int pull)
{
	pr_info("%s enter\n", __func__);
	return 0;
}

static int wusb3801_set_polarity(struct tcpc_device *tcpc, int polarity)
{
	pr_info("%s enter\n", __func__);
	return 0;
}

static int wusb3801_set_vconn(struct tcpc_device *tcpc, int enable)
{
	pr_info("%s enter\n", __func__);
	return 0;
}

static int wusb3801_tcpc_deinit(struct tcpc_device *tcpc_dev)
{
	pr_info("%s enter\n", __func__);
	return 0;
}

static struct tcpc_ops wusb3801_tcpc_ops = {
	.init = wusb3801_tcpc_init,
	.alert_status_clear = wusb3801_alert_status_clear,
	.fault_status_clear = wusb3801_fault_status_clear,
	.get_alert_mask = wusb3801_get_alert_mask,
	.get_alert_status_and_mask = wusb3801_get_alert_status_and_mask,
	.get_power_status = wusb3801_get_power_status,
	.get_fault_status = wusb3801_get_fault_status,
	.get_cc = wusb3801_get_cc,
	.set_cc = wusb3801_set_cc,
	.set_polarity = wusb3801_set_polarity,
	.set_vconn = wusb3801_set_vconn,
	.deinit = wusb3801_tcpc_deinit,
};

static struct device_node *wusb3801_find_tcpc_node(void)
{
	struct device_node *np;

	/* 4.19 mt6370_pd.dtsi exported type_c_port0; 6.6 selene keeps the
	 * same tcpc description on the root rt1711_type_c_port0 node.
	 */
	np = of_find_node_by_name(NULL, "type_c_port0");
	if (!np)
		np = of_find_node_by_name(NULL, "rt1711_type_c_port0");
	return np;
}

static int wusb3801_gpio_from_node(struct device_node *np, int *gpio)
{
	int ret;
	u32 num;

	if (!np)
		return -ENODEV;

	ret = of_get_named_gpio(np, "wusb3801,intr_gpio", 0);
	if (ret < 0)
		ret = of_get_named_gpio(np, "wusb3801,int-gpio", 0);
	if (ret < 0)
		ret = of_get_named_gpio(np, "mt6370pd,intr_gpio", 0);
	if (ret < 0)
		ret = of_get_named_gpio(np, "rt1711pd,intr_gpio", 0);
	if (ret >= 0) {
		*gpio = ret;
		return 0;
	}

	if (!of_property_read_u32(np, "mt6370pd,intr_gpio_num", &num) ||
	    !of_property_read_u32(np, "rt1711pd,intr_gpio_num", &num)) {
		*gpio = num;
		return 0;
	}
	return ret;
}

static int mt_parse_dt(struct wusb3801_chip *chip, struct device *dev)
{
	struct device_node *np = dev->of_node;
	struct device_node *port_np = NULL;
	int ret;

	if (!np)
		return -EINVAL;

	pr_info("%s\n", __func__);

	ret = wusb3801_gpio_from_node(np, &chip->irq_gpio);
	if (ret < 0) {
		port_np = wusb3801_find_tcpc_node();
		if (!port_np) {
			pr_err("%s find node type_c_port0 fail\n", __func__);
			return -ENODEV;
		}
		ret = wusb3801_gpio_from_node(port_np, &chip->irq_gpio);
		of_node_put(port_np);
		if (ret < 0) {
			pr_err("%s no intr_gpio info\n", __func__);
			return ret;
		}
	}

	return 0;
}

static void wusb3801_first_check_typec_work(struct work_struct *work)
{
	struct wusb3801_chip *chip = container_of(work, struct wusb3801_chip,
						  first_check_typec_work.work);
	int status, type, rc, int_sts;

	tcpci_lock_typec(chip->tcpc);
	/* get interrupt */
	rc = wusb3801_i2c_read8(chip->tcpc, WUSB3801_REG_INTERRUPT);
	if (rc < 0) {
		pr_err("%s: failed to read interrupt\n", __func__);
		tcpci_unlock_typec(chip->tcpc);
		return;
	}
	int_sts = rc & WUSB3801_INT_STS_MASK;

	first_check_flag = 1;
	rc = wusb3801_i2c_read8(chip->tcpc, WUSB3801_REG_STATUS);
	if (rc < 0) {
		pr_err("%s: failed to read reg status\n", __func__);
		tcpci_unlock_typec(chip->tcpc);
		return;
	}
	pr_info("%s WUSB3801_REG_STATUS : 0x%02x\n", __func__, rc);
	pr_info("%s: int_sts[0x%02x]\n", __func__, int_sts);

	status = (rc & WUSB3801_ATTACH) ? true : false;
	type = status ? (rc & WUSB3801_TYPE_MASK) : WUSB3801_TYPE_INVALID;
	pr_info("sts[0x%02x], type[0x%02x]\n", status, type);

	if (status) {
		switch (type) {
		case WUSB3801_TYPE_SNK:
			chip->tcpc->typec_attach_new = TYPEC_ATTACHED_SRC;
			tcpci_source_vbus(chip->tcpc, TCP_VBUS_CTRL_TYPEC,
					  TCPC_VBUS_SOURCE_5V, 0);
			tcpci_notify_typec_state(chip->tcpc);
			chip->tcpc->typec_attach_old = TYPEC_ATTACHED_SRC;
			break;
		case WUSB3801_TYPE_SRC:
			chip->tcpc->typec_attach_new = TYPEC_ATTACHED_SNK;
			tcpci_notify_typec_state(chip->tcpc);
			chip->tcpc->typec_attach_old = TYPEC_ATTACHED_SNK;
			break;
		default:
			pr_err("%s: Unknown type[0x%02x]\n", __func__, type);
			break;
		}
	}
	tcpci_unlock_typec(chip->tcpc);
}

static int wusb3801_tcpcdev_init(struct wusb3801_chip *chip, struct device *dev)
{
	struct tcpc_desc *desc;
	struct device_node *port_np;
	struct device_node *np;
	u32 val, len;
	const char *name = "type_c_port0";

	port_np = wusb3801_find_tcpc_node();
	np = port_np ? port_np : dev->of_node;
	if (!np) {
		pr_err("%s find node type_c_port0 fail\n", __func__);
		return -ENODEV;
	}

	desc = devm_kzalloc(dev, sizeof(*desc), GFP_KERNEL);
	if (!desc) {
		of_node_put(port_np);
		return -ENOMEM;
	}

	if (of_property_read_u32(np, "mt-tcpc,role_def", &val) >= 0 ||
	    of_property_read_u32(np, "mt-tcpc,role-def", &val) >= 0 ||
	    of_property_read_u32(np, "rt-tcpc,role_def", &val) >= 0 ||
	    of_property_read_u32(np, "rt-tcpc,role-def", &val) >= 0) {
		if (val >= TYPEC_ROLE_NR)
			desc->role_def = TYPEC_ROLE_DRP;
		else
			desc->role_def = val;
	} else {
		dev_info(dev, "use default Role DRP\n");
		desc->role_def = TYPEC_ROLE_DRP;
	}

	if (of_property_read_u32(np, "mt-tcpc,rp_level", &val) >= 0 ||
	    of_property_read_u32(np, "mt-tcpc,rp-level", &val) >= 0 ||
	    of_property_read_u32(np, "rt-tcpc,rp_level", &val) >= 0 ||
	    of_property_read_u32(np, "rt-tcpc,rp-level", &val) >= 0) {
		switch (val) {
		case 0: /* RP Default */
			desc->rp_lvl = TYPEC_CC_RP_DFT;
			break;
		case 1: /* RP 1.5V */
			desc->rp_lvl = TYPEC_CC_RP_1_5;
			break;
		case 2: /* RP 3.0V */
			desc->rp_lvl = TYPEC_CC_RP_3_0;
			break;
		default:
			break;
		}
	}
	desc->rp_lvl = TYPEC_CC_RP_1_5;

	if (of_property_read_string(np, "mt-tcpc,name", &name) < 0)
		of_property_read_string(np, "rt-tcpc,name", &name);
	of_node_put(port_np);

	len = strlen(name);
	desc->name = devm_kzalloc(dev, len + 1, GFP_KERNEL);
	if (!desc->name)
		return -ENOMEM;

	strscpy((char *)desc->name, name, len + 1);

	chip->tcpc_desc = desc;

	chip->tcpc = tcpc_device_register(dev, desc, &wusb3801_tcpc_ops, chip);
	if (IS_ERR_OR_NULL(chip->tcpc))
		return -EINVAL;

	chip->tcpc->typec_attach_old = TYPEC_UNATTACHED;
	chip->tcpc->typec_attach_new = TYPEC_UNATTACHED;
	schedule_delayed_work(&chip->first_check_typec_work,
			      msecs_to_jiffies(3000));
	return 0;
}

static inline int wusb3801_check_revision(struct i2c_client *client)
{
	int rc;

	rc = i2c_smbus_read_byte_data(client, WUSB3801_REG_VERSION_ID);
	if (rc < 0)
		return rc;

	pr_info("VendorID register: 0x%02x\n", rc);
	if ((rc & WUSB3801_VENDOR_ID_MASK) != WUSB3801_VENDOR_ID)
		return -EINVAL;

	pr_info("Vendor id: 0x%02x, Version id: 0x%02x\n",
		rc & WUSB3801_VENDOR_ID_MASK,
		(rc & WUSB3801_VERSION_ID_MASK) >> 3);

	rc = i2c_smbus_read_byte_data(client, WUSB3801_REG_TEST_01);
	if (rc > 0)
		pr_info("VendorSUBID register: 0x%02x\n",
			rc & WUSB3801_VENDOR_SUB_ID_MASK);

	return WUSB3801_VENDOR_ID;
}

static ssize_t wusb3801_regdump_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct wusb3801_chip *chip = i2c_get_clientdata(client);
	int i, rc, ret = 0;

	tcpci_lock_typec(chip->tcpc);
	for (i = WUSB3801_REG_VERSION_ID; i <= WUSB3801_REG_TEST_12; i++) {
		rc = i2c_smbus_read_byte_data(chip->client, (uint8_t)i);
		if (rc < 0) {
			pr_err("cannot read 0x%02x\n", i);
			rc = 0;
		}
		ret += scnprintf(buf + ret, PAGE_SIZE - ret,
				 "from 0x%02x read 0x%02x\n", (uint8_t)i, rc);
	}
	tcpci_unlock_typec(chip->tcpc);
	return ret;
}

static DEVICE_ATTR_RO(wusb3801_regdump);


static int wusb3801_i2c_probe(struct i2c_client *client)
{
	struct wusb3801_chip *chip;
	int ret = 0, chip_id;
	int i, rc;
	bool use_dt = client->dev.of_node != NULL;

	pr_info("%s\n", __func__);
	if (i2c_check_functionality(client->adapter,
				    I2C_FUNC_SMBUS_I2C_BLOCK |
				    I2C_FUNC_SMBUS_BYTE_DATA))
		pr_info("I2C functionality : OK...\n");
	else
		pr_info("I2C functionality check : failure...\n");

	chip_id = wusb3801_check_revision(client);
	if (chip_id < 0) {
		chip_id = wusb3801_check_revision(client);
		if (chip_id < 0)
			return chip_id;
	}

	chip = devm_kzalloc(&client->dev, sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;

	if (use_dt) {
		ret = mt_parse_dt(chip, &client->dev);
		if (ret < 0)
			return ret;
	} else {
		dev_err(&client->dev, "no dts node\n");
		return -ENODEV;
	}

	chip->dev = &client->dev;
	chip->client = client;
	sema_init(&chip->io_lock, 1);
	sema_init(&chip->suspend_lock, 1);
	i2c_set_clientdata(client, chip);
	INIT_DELAYED_WORK(&chip->first_check_typec_work,
			  wusb3801_first_check_typec_work);
	chip->irq_wake_lock = wakeup_source_register(chip->dev,
						     "wusb3801_irq_wakelock");
	chip->i2c_wake_lock = wakeup_source_register(chip->dev,
						     "wusb3801_i2c_wakelock");

	chip->chip_id = chip_id;
	pr_info("wusb3801_chipID = 0x%0x\n", chip_id);

	ret = wusb3801_tcpcdev_init(chip, &client->dev);
	if (ret < 0) {
		dev_err(&client->dev, "wusb3801 tcpc dev init fail\n");
		goto err_tcpc_reg;
	}

	ret = wusb3801_init_alert(chip->tcpc);
	if (ret < 0) {
		pr_err("wusb3801 init alert fail\n");
		goto err_irq_init;
	}

	ret = device_create_file(&client->dev, &dev_attr_wusb3801_regdump);
	if (ret < 0) {
		dev_err(&client->dev, "failed to create dev_attr_wusb3801_regdump\n");
		ret = -ENODEV;
		goto err_create_fregdump_file;
	}

	wusb3801_i2c_write8(chip->tcpc, WUSB3801_REG_CONTROL0, 0x24);

	for (i = WUSB3801_REG_VERSION_ID; i <= WUSB3801_REG_TEST_12; i++) {
		rc = i2c_smbus_read_byte_data(chip->client, (uint8_t)i);
		if (rc < 0) {
			pr_err("cannot read 0x%02x\n", i);
			rc = 0;
		}
		pr_err("from 0x%02x read 0x%02x\n", (uint8_t)i, rc);
	}

#if IS_ENABLED(CONFIG_CHARGER_BQ2589X)
	bq2589x_register_cdp_resume_cb(wusb3801_intr_handler_resume);
#endif

	pr_info("%s probe OK!\n", __func__);
	return 0;

err_create_fregdump_file:
	if (chip->irq > 0)
		devm_free_irq(chip->dev, chip->irq, chip);
	if (chip->irq_worker_task)
		kthread_stop(chip->irq_worker_task);
err_irq_init:
	tcpc_device_unregister(chip->dev, chip->tcpc);
err_tcpc_reg:
	wakeup_source_unregister(chip->i2c_wake_lock);
	wakeup_source_unregister(chip->irq_wake_lock);
	return ret;
}

static void wusb3801_i2c_remove(struct i2c_client *client)
{
	struct wusb3801_chip *chip = i2c_get_clientdata(client);

	if (chip) {
#if IS_ENABLED(CONFIG_CHARGER_BQ2589X)
		bq2589x_register_cdp_resume_cb(NULL);
		g_3801_chip = NULL;
#endif
		cancel_delayed_work_sync(&chip->first_check_typec_work);
		if (chip->irq > 0)
			devm_free_irq(chip->dev, chip->irq, chip);
		if (chip->irq_worker_task)
			kthread_stop(chip->irq_worker_task);
		tcpc_device_unregister(chip->dev, chip->tcpc);
		device_remove_file(&client->dev, &dev_attr_wusb3801_regdump);
		wakeup_source_unregister(chip->i2c_wake_lock);
		wakeup_source_unregister(chip->irq_wake_lock);
	}
}

#ifdef CONFIG_PM
static int __maybe_unused wusb3801_i2c_suspend(struct device *dev)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct wusb3801_chip *chip = i2c_get_clientdata(client);

	if (chip)
		down(&chip->suspend_lock);

	return 0;
}

static int __maybe_unused wusb3801_i2c_resume(struct device *dev)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct wusb3801_chip *chip = i2c_get_clientdata(client);

	if (chip)
		up(&chip->suspend_lock);

	return 0;
}

static const struct dev_pm_ops wusb3801_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(wusb3801_i2c_suspend, wusb3801_i2c_resume)
};
#define wusb3801_PM_OPS (&wusb3801_pm_ops)
#else
#define wusb3801_PM_OPS (NULL)
#endif /* CONFIG_PM */

static void wusb3801_shutdown(struct i2c_client *client)
{
	struct wusb3801_chip *chip = i2c_get_clientdata(client);

	if (chip) {
		/* Please reset IC here */
		wusb3801_i2c_write8(chip->tcpc, WUSB3801_REG_CONTROL0, 0x00);
		if (chip->irq)
			disable_irq(chip->irq);
	}
}

static const struct i2c_device_id wusb3801_id_table[] = {
	{"wusb3801", 0},
	{},
};
MODULE_DEVICE_TABLE(i2c, wusb3801_id_table);

static const struct of_device_id rt_match_table[] = {
	{ .compatible = "mediatek,usb_type_c" },
	{},
};
MODULE_DEVICE_TABLE(of, rt_match_table);

static struct i2c_driver wusb3801_driver = {
	.driver = {
		.name = "usb_type_c",
		.owner = THIS_MODULE,
		.of_match_table = rt_match_table,
		.pm = wusb3801_PM_OPS,
	},
	.probe = wusb3801_i2c_probe,
	.remove = wusb3801_i2c_remove,
	.shutdown = wusb3801_shutdown,
	.id_table = wusb3801_id_table,
};

static int __init wusb3801_init(void)
{
	struct device_node *np;

	pr_info("%s (%s): initializing...\n", __func__, WUSB3801_DRV_VERSION);
	np = of_find_node_by_name(NULL, "usb_type_c");
	if (np != NULL) {
		pr_info("usb_type_c node found...\n");
		of_node_put(np);
	} else {
		pr_info("usb_type_c node not found...\n");
	}

	return i2c_add_driver(&wusb3801_driver);
}
subsys_initcall(wusb3801_init);

static void __exit wusb3801_exit(void)
{
	i2c_del_driver(&wusb3801_driver);
}
module_exit(wusb3801_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("wusb3801 TCPC Driver");
MODULE_VERSION(WUSB3801_DRV_VERSION);
