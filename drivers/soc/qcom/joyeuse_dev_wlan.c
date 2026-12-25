// SPDX-License-Identifier: GPL-2.0-only
/*
 * Compatibility /dev/wlan control node for Xiaomi miatoll/curtana vendor.
 *
 * The 4.14-era android.hardware.wifi-service on miatoll is built with:
 *   WIFI_DRIVER_STATE_CTRL_PARAM := "/dev/wlan"
 *   WIFI_DRIVER_STATE_ON         := "ON"
 *   WIFI_DRIVER_STATE_OFF        := "OFF"
 * Without /dev/wlan, WifiHAL fails immediately with:
 *   "Failed to access driver state control param No such file or directory"
 *   "Failed to load WiFi driver"
 *   "Wifi HAL start failed"
 *
 * On this 5.10 kernel, qcacld-3.0 is built in and auto-loads at boot, so
 * providing /dev/wlan lets android.hardware.wifi-service initialize cleanly.
 */
#define pr_fmt(fmt) "dev_wlan: " fmt

#include <linux/fs.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>

static char wlan_state[32] = "OFF\n";
static DEFINE_MUTEX(wlan_state_lock);

static ssize_t dev_wlan_read(struct file *filp, char __user *buf,
			     size_t count, loff_t *ppos)
{
	ssize_t ret;

	mutex_lock(&wlan_state_lock);
	ret = simple_read_from_buffer(buf, count, ppos, wlan_state,
				      strlen(wlan_state));
	mutex_unlock(&wlan_state_lock);
	return ret;
}

static ssize_t dev_wlan_write(struct file *filp, const char __user *buf,
			      size_t count, loff_t *ppos)
{
	char tmp[32];
	size_t n = min_t(size_t, count, sizeof(tmp) - 1);

	if (copy_from_user(tmp, buf, n))
		return -EFAULT;
	tmp[n] = '\0';

	mutex_lock(&wlan_state_lock);
	strscpy(wlan_state, tmp, sizeof(wlan_state));
	mutex_unlock(&wlan_state_lock);

	pr_info("state write: '%s'\n", strim(tmp));
	return count;
}

static const struct file_operations dev_wlan_fops = {
	.owner = THIS_MODULE,
	.read = dev_wlan_read,
	.write = dev_wlan_write,
	.llseek = noop_llseek,
};

static struct miscdevice dev_wlan_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "wlan",
	.fops = &dev_wlan_fops,
	.mode = 0660,
};

static int __init dev_wlan_init(void)
{
	int ret = misc_register(&dev_wlan_misc);

	if (ret)
		pr_err("failed to register /dev/wlan: %d\n", ret);
	else
		pr_info("registered /dev/wlan compat node\n");
	return ret;
}
late_initcall(dev_wlan_init);
