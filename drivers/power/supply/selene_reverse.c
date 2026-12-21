// SPDX-License-Identifier: GPL-2.0
/* K19A DP/DM switch. TCPM and extcon retain ownership of role and VBUS. */
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <tcpci_core.h>

struct selene_reverse {
	struct gpio_desc *select;
	struct tcpc_device *port;
	struct notifier_block nb;
	struct mutex lock;
	bool sourcing;
};

static ssize_t reverse_chg_status_show(struct device *dev,
				       struct device_attribute *attr, char *buf)
{
	struct selene_reverse *r = power_supply_get_drvdata(dev_get_drvdata(dev));
	int value = gpiod_get_value_cansleep(r->select);

	if (value < 0)
		return value;
	return sysfs_emit(buf, "%d\n", value);
}
static DEVICE_ATTR_RO(reverse_chg_status);

static ssize_t reverse_chg_otg_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t count)
{
	struct selene_reverse *r = power_supply_get_drvdata(dev_get_drvdata(dev));
	bool enable;
	int ret;

	ret = kstrtobool(buf, &enable);
	if (ret)
		return ret;

	mutex_lock(&r->lock);
	/* Never connect D+ to D- while sinking power or before source VBUS. */
	if (enable && (!r->sourcing ||
		       tcpm_inquire_typec_attach_state(r->port) != TYPEC_ATTACHED_SRC))
		ret = -EBUSY;
	else
		gpiod_set_value_cansleep(r->select, enable);
	mutex_unlock(&r->lock);
	if (ret)
		return ret;
	return count;
}
static DEVICE_ATTR(reverse_chg_otg, 0644, reverse_chg_status_show, reverse_chg_otg_store);

static struct attribute *selene_usb_attrs[] = {
	&dev_attr_reverse_chg_status.attr,
	&dev_attr_reverse_chg_otg.attr,
	NULL,
};
ATTRIBUTE_GROUPS(selene_usb);

static int selene_usb_get(struct power_supply *psy,
			  enum power_supply_property prop,
			  union power_supply_propval *val)
{
	struct selene_reverse *r = power_supply_get_drvdata(psy);

	if (prop != POWER_SUPPLY_PROP_ONLINE)
		return -EINVAL;
	val->intval = tcpm_inquire_typec_attach_state(r->port) == TYPEC_ATTACHED_SNK;
	return 0;
}

static const enum power_supply_property selene_usb_props[] = {
	POWER_SUPPLY_PROP_ONLINE,
};

static const struct power_supply_desc selene_usb_desc = {
	.name = "usb",
	.type = POWER_SUPPLY_TYPE_USB,
	.properties = selene_usb_props,
	.num_properties = ARRAY_SIZE(selene_usb_props),
	.get_property = selene_usb_get,
};

static int selene_reverse_notify(struct notifier_block *nb, unsigned long event,
				 void *data)
{
	struct selene_reverse *r = container_of(nb, struct selene_reverse, nb);
	struct tcp_notify *n = data;

	mutex_lock(&r->lock);
	if (event == TCP_NOTIFY_SOURCE_VBUS)
		r->sourcing = n->vbus_state.mv == 5000;
	else if ((event == TCP_NOTIFY_TYPEC_STATE &&
		  n->typec_state.new_state != TYPEC_ATTACHED_SRC) ||
		 (event == TCP_NOTIFY_PR_SWAP && n->swap_state.new_role != PD_ROLE_SOURCE) ||
		 (event == TCP_NOTIFY_SINK_VBUS && n->vbus_state.mv))
		r->sourcing = false;
	if (!r->sourcing)
		gpiod_set_value_cansleep(r->select, 0);
	mutex_unlock(&r->lock);
	return NOTIFY_OK;
}

static void selene_reverse_release(void *data)
{
	struct selene_reverse *r = data;

	unregister_tcp_dev_notifier(r->port, &r->nb, TCP_NOTIFY_TYPE_ALL);
	gpiod_set_value_cansleep(r->select, 0);
	put_device(&r->port->dev);
}

static int selene_reverse_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct power_supply_config cfg = { };
	struct selene_reverse *r;
	struct power_supply *psy;
	int ret;

	if (!of_property_present(dev->of_node, "reverse-gpio"))
		return -ENODEV;
	r = devm_kzalloc(dev, sizeof(*r), GFP_KERNEL);
	if (!r)
		return -ENOMEM;
	r->select = devm_gpiod_get(dev, "reverse", GPIOD_OUT_LOW);
	if (IS_ERR(r->select))
		return dev_err_probe(dev, PTR_ERR(r->select), "reverse switch\n");
	r->port = tcpc_dev_get_by_name("type_c_port0");
	if (!r->port)
		return -EPROBE_DEFER;
	mutex_init(&r->lock);
	r->nb.notifier_call = selene_reverse_notify;
	ret = register_tcp_dev_notifier(r->port, &r->nb, TCP_NOTIFY_TYPE_ALL);
	if (ret) {
		put_device(&r->port->dev);
		return ret;
	}
	ret = devm_add_action_or_reset(dev, selene_reverse_release, r);
	if (ret)
		return ret;
	platform_set_drvdata(pdev, r);
	cfg.drv_data = r;
	cfg.attr_grp = selene_usb_groups;
	psy = devm_power_supply_register(dev, &selene_usb_desc, &cfg);
	return PTR_ERR_OR_ZERO(psy);
}

static void selene_reverse_shutdown(struct platform_device *pdev)
{
	struct selene_reverse *r = platform_get_drvdata(pdev);

	mutex_lock(&r->lock);
	r->sourcing = false;
	gpiod_set_value_cansleep(r->select, 0);
	mutex_unlock(&r->lock);
}

static const struct of_device_id selene_reverse_match[] = {
	{ .compatible = "mediatek,mt-charger" },
	{}
};
MODULE_DEVICE_TABLE(of, selene_reverse_match);

static struct platform_driver selene_reverse_driver = {
	.driver = {
		.name = "selene-reverse",
		.of_match_table = selene_reverse_match,
	},
	.probe = selene_reverse_probe,
	.shutdown = selene_reverse_shutdown,
};
module_platform_driver(selene_reverse_driver);
MODULE_DESCRIPTION("Selene reverse charging DP/DM switch");
MODULE_LICENSE("GPL");
