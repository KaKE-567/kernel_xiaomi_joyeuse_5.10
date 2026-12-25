// SPDX-License-Identifier: GPL-2.0-only
/*
 * /dev/subsys_* and /sys/bus/msm_subsys of the 4.14 subsystem restart driver
 * on top of remoteproc. The Android vendor programs (pm-service, cnss-daemon,
 * thermal, init scripts) look for the modem and the DSPs there.
 */
#define pr_fmt(fmt) "subsys_compat: " fmt

#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/remoteproc.h>
#include <linux/slab.h>

struct subsys_compat {
	struct platform_device *stock;	/* parent with the name of the 4.14 kernel */
	struct device dev;	/* on the msm_subsys bus */
	struct rproc *rproc;	/* NULL: known to user space, not driven here */
	const char *name;
	bool related;		/* restart_level RELATED or SYSTEM */
	int minor;
};

#define to_sc(d) container_of(d, struct subsys_compat, dev)

static struct bus_type subsys_bus = { .name = "msm_subsys" };
static struct class *subsys_class;
static struct subsys_compat **subsys;
static int subsys_nr;
static dev_t subsys_devt;
static struct cdev subsys_cdev;

static ssize_t name_show(struct device *dev, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%s\n", to_sc(dev)->name);
}
static DEVICE_ATTR_RO(name);

static ssize_t state_show(struct device *dev, struct device_attribute *a, char *buf)
{
	struct rproc *r = to_sc(dev)->rproc;
	const char *s = "OFFLINE";

	if (r && r->state == RPROC_RUNNING)
		s = "ONLINE";
	else if (r && r->state == RPROC_CRASHED)
		s = "CRASHED";
	return sysfs_emit(buf, "%s\n", s);
}
static DEVICE_ATTR_RO(state);

static ssize_t crash_count_show(struct device *dev, struct device_attribute *a, char *buf)
{
	struct rproc *r = to_sc(dev)->rproc;

	return sysfs_emit(buf, "%u\n", r ? r->crash_cnt : 0);
}
static DEVICE_ATTR_RO(crash_count);

static ssize_t firmware_name_show(struct device *dev, struct device_attribute *a, char *buf)
{
	struct subsys_compat *sc = to_sc(dev);

	return sysfs_emit(buf, "%s\n", sc->name);
}
static DEVICE_ATTR_RO(firmware_name);

static ssize_t restart_level_show(struct device *dev, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%s\n", to_sc(dev)->related ? "RELATED" : "SYSTEM");
}

static ssize_t restart_level_store(struct device *dev, struct device_attribute *a,
				   const char *buf, size_t count)
{
	struct subsys_compat *sc = to_sc(dev);
	bool related;

	if (sysfs_streq(buf, "RELATED") || sysfs_streq(buf, "related"))
		related = true;
	else if (sysfs_streq(buf, "SYSTEM") || sysfs_streq(buf, "system"))
		related = false;
	else
		return -EPERM;

	sc->related = related;
	if (sc->rproc)
		sc->rproc->recovery_disabled = !related;
	return count;
}
static DEVICE_ATTR_RW(restart_level);

static struct attribute *subsys_attrs[] = {
	&dev_attr_name.attr,
	&dev_attr_state.attr,
	&dev_attr_crash_count.attr,
	&dev_attr_firmware_name.attr,
	&dev_attr_restart_level.attr,
	NULL
};
ATTRIBUTE_GROUPS(subsys);

/* An open file is a vote for the subsystem, as in 4.14. */
static int subsys_open(struct inode *inode, struct file *file)
{
	struct subsys_compat *sc = subsys[iminor(inode)];
	int ret;

	if (!sc->rproc)
		return -ENODEV;
	ret = rproc_boot(sc->rproc);
	if (ret) {
		pr_err("%s did not start: %d\n", sc->name, ret);
		return ret;
	}
	file->private_data = sc;
	return 0;
}

static int subsys_release(struct inode *inode, struct file *file)
{
	struct subsys_compat *sc = file->private_data;

	rproc_shutdown(sc->rproc);
	return 0;
}

static const struct file_operations subsys_fops = {
	.owner = THIS_MODULE,
	.open = subsys_open,
	.release = subsys_release,
	.llseek = noop_llseek,
};

static void subsys_dev_release(struct device *dev)
{
	struct subsys_compat *sc = to_sc(dev);

	if (sc->rproc)
		rproc_put(sc->rproc);
	kfree(sc);
}

static int subsys_add(struct device *soc, struct device_node *np, int i)
{
	struct subsys_compat *sc;
	struct device *node;
	const char *stock;
	u32 handle;
	int ret;

	sc = kzalloc(sizeof(*sc), GFP_KERNEL);
	if (!sc)
		return -ENOMEM;

	sc->minor = i;
	device_initialize(&sc->dev);
	sc->dev.bus = &subsys_bus;
	sc->dev.groups = subsys_groups;
	sc->dev.release = subsys_dev_release;
	dev_set_name(&sc->dev, "subsys%d", i);
	of_property_read_string(np, "label", &sc->name);

	/* e.g. /devices/platform/soc/4080000.qcom,mss/subsys0: known to the policy */
	if (!of_property_read_string(np, "qcom,stock-device", &stock)) {
		sc->stock = platform_device_alloc(stock, PLATFORM_DEVID_NONE);
		if (!sc->stock) {
			ret = -ENOMEM;
			goto err;
		}
		sc->stock->dev.parent = soc;
		ret = platform_device_add(sc->stock);
		if (ret) {
			platform_device_put(sc->stock);
			sc->stock = NULL;
			goto err;
		}
		sc->dev.parent = &sc->stock->dev;
	}

	if (!of_property_read_u32(np, "qcom,rproc-handle", &handle)) {
		sc->rproc = rproc_get_by_phandle(handle);
		if (!sc->rproc) {
			ret = -EPROBE_DEFER;
			goto err_stock;
		}
		sc->related = !sc->rproc->recovery_disabled;
	}

	ret = device_add(&sc->dev);
	if (ret)
		goto err_stock;

	node = device_create(subsys_class, &sc->dev, subsys_devt + i, NULL,
			     "subsys_%s", sc->name);
	if (IS_ERR(node)) {
		ret = PTR_ERR(node);
		device_del(&sc->dev);
		goto err_stock;
	}
	subsys[i] = sc;
	return 0;
err_stock:
	if (sc->stock)
		platform_device_unregister(sc->stock);
err:
	put_device(&sc->dev);
	return ret;
}

static void subsys_del_all(void)
{
	struct platform_device *stock;

	while (subsys_nr--) {
		device_destroy(subsys_class, subsys_devt + subsys_nr);
		stock = subsys[subsys_nr]->stock;
		device_unregister(&subsys[subsys_nr]->dev);
		if (stock)
			platform_device_unregister(stock);
	}
	subsys_nr = 0;
}

static int subsys_compat_probe(struct platform_device *pdev)
{
	int n = of_get_available_child_count(pdev->dev.of_node), ret;
	struct device_node *np;

	subsys = devm_kcalloc(&pdev->dev, n, sizeof(*subsys), GFP_KERNEL);
	if (!subsys)
		return -ENOMEM;

	ret = alloc_chrdev_region(&subsys_devt, 0, n, "subsys");
	if (ret)
		return ret;

	for_each_available_child_of_node(pdev->dev.of_node, np) {
		ret = subsys_add(pdev->dev.parent, np, subsys_nr);
		if (ret) {
			of_node_put(np);
			goto err;
		}
		subsys_nr++;
	}

	cdev_init(&subsys_cdev, &subsys_fops);
	ret = cdev_add(&subsys_cdev, subsys_devt, n);
	if (ret)
		goto err;
	return 0;
err:
	subsys_del_all();
	unregister_chrdev_region(subsys_devt, n);
	return ret;
}

static const struct of_device_id subsys_compat_match[] = {
	{ .compatible = "joyeuse,subsys-compat" },
	{}
};

static struct platform_driver subsys_compat_driver = {
	.probe = subsys_compat_probe,
	.driver = {
		.name = "subsys_compat",
		.of_match_table = subsys_compat_match,
		.suppress_bind_attrs = true,
	},
};

static int __init subsys_compat_init(void)
{
	int ret = bus_register(&subsys_bus);

	if (ret)
		return ret;
	subsys_class = class_create(THIS_MODULE, "subsys");
	if (IS_ERR(subsys_class)) {
		bus_unregister(&subsys_bus);
		return PTR_ERR(subsys_class);
	}
	return platform_driver_register(&subsys_compat_driver);
}
device_initcall(subsys_compat_init);

MODULE_LICENSE("GPL v2");
