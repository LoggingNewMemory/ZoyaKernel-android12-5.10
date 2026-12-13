// SPDX-License-Identifier: GPL-3.0-only
// drivers/Kana/zoya_charge_stop.c
// Zoya Universal GKI Charge Stop — POWER_SUPPLY_PROP_ONLINE cutoff
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/device.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/power_supply.h>
#include <linux/string.h>
#include <linux/workqueue.h>
#include <linux/zoya_charge_stop.h>
#include <linux/zoyakernel.h>
#include "IOCTL_Library.h"

#define ZOYA_AUTO_STOP_MIN_PCT     80
#define ZOYA_AUTO_STOP_MAX_PCT     95
#define ZOYA_AUTO_STOP_DEFAULT_PCT 80
#define ZOYA_AUTO_STOP_HYSTERESIS  3

bool zoya_charge_stop_enabled = false;
static bool manual_stop_enabled = false;
static bool auto_stop_enabled = false;
static int auto_stop_threshold = ZOYA_AUTO_STOP_DEFAULT_PCT;
static bool auto_stop_triggered = false;

static bool manual_override = false;
static bool auto_override = false;
static bool threshold_override = false;

static DEFINE_MUTEX(zoya_charge_stop_lock);

static char usb_psy_name[64];
static int usb_orig_online;
static bool usb_online_saved;

static struct delayed_work charge_stop_init_work;
static struct work_struct auto_stop_work;

bool zoya_charge_stop_is_enabled(void)
{
	return READ_ONCE(zoya_charge_stop_enabled);
}
EXPORT_SYMBOL(zoya_charge_stop_is_enabled);

bool zoya_charge_stop_should_clamp(enum power_supply_property psp)
{
	return READ_ONCE(zoya_charge_stop_enabled) &&
	       psp == POWER_SUPPLY_PROP_ONLINE;
}
EXPORT_SYMBOL(zoya_charge_stop_should_clamp);

static bool is_usb_psy(struct power_supply *psy)
{
	if (!psy || !psy->desc)
		return false;

	if (psy->desc->num_usb_types > 0)
		return true;

	switch (psy->desc->type) {
	case POWER_SUPPLY_TYPE_USB:
	case POWER_SUPPLY_TYPE_USB_DCP:
	case POWER_SUPPLY_TYPE_USB_CDP:
	case POWER_SUPPLY_TYPE_USB_ACA:
	case POWER_SUPPLY_TYPE_USB_TYPE_C:
	case POWER_SUPPLY_TYPE_USB_PD:
	case POWER_SUPPLY_TYPE_USB_PD_DRP:
		return true;
	default:
		return false;
	}
}

static int find_usb_psy_cb(struct device *dev, void *data)
{
	struct power_supply *psy = dev_get_drvdata(dev);
	struct power_supply **out = data;

	if (!psy || !psy->desc || !psy->desc->name)
		return 0;

	if (!is_usb_psy(psy))
		return 0;

	if (power_supply_property_is_writeable(psy, POWER_SUPPLY_PROP_ONLINE) <= 0)
		return 0;

	*out = power_supply_get_by_name(psy->desc->name);
	return *out ? 1 : 0;
}

static struct power_supply *get_usb_psy(void)
{
	struct power_supply *psy;

	psy = power_supply_get_by_name("usb");
	if (psy) {
		if (power_supply_property_is_writeable(psy, POWER_SUPPLY_PROP_ONLINE) > 0)
			return psy;
		power_supply_put(psy);
	}

	psy = NULL;
	if (power_supply_class)
		class_for_each_device(power_supply_class, NULL, &psy, find_usb_psy_cb);

	return psy;
}

static void charge_stop_apply_locked(bool stop)
{
	struct power_supply *psy;

	if (stop) {
		union power_supply_propval cur, after, zero = { .intval = 0 };

		psy = get_usb_psy();
		if (!psy)
			return;

		if (power_supply_get_property(psy, POWER_SUPPLY_PROP_ONLINE, &cur) == 0 &&
		    cur.intval > 0) {
			if (!usb_online_saved) {
				strlcpy(usb_psy_name, psy->desc->name, sizeof(usb_psy_name));
				usb_orig_online = cur.intval;
				usb_online_saved = true;
			}

			if (power_supply_set_property(psy, POWER_SUPPLY_PROP_ONLINE, &zero) == 0 &&
			    power_supply_get_property(psy, POWER_SUPPLY_PROP_ONLINE, &after) == 0 &&
			    after.intval == 0) {
				pr_info("zoya_charge_stop: cut online on %s (was %d)\n",
					psy->desc->name, cur.intval);
			}
		}

		power_supply_put(psy);
	} else if (usb_online_saved) {
		union power_supply_propval val = { .intval = usb_orig_online };

		psy = power_supply_get_by_name(usb_psy_name);
		if (psy) {
			power_supply_set_property(psy, POWER_SUPPLY_PROP_ONLINE, &val);
			power_supply_put(psy);
		}
		usb_online_saved = false;
	}
}

static void charge_stop_sync_locked(void)
{
	bool effective = manual_stop_enabled || (auto_stop_enabled && auto_stop_triggered);

	if (effective != zoya_charge_stop_enabled) {
		WRITE_ONCE(zoya_charge_stop_enabled, effective);
		charge_stop_apply_locked(effective);
	} else if (effective) {
		/* Ensure any newly active online supply is also cut */
		charge_stop_apply_locked(true);
	}
}

static int psy_battery_cap_cb(struct device *dev, void *data)
{
	struct power_supply *psy = dev_get_drvdata(dev);
	union power_supply_propval val;
	int *out_cap = data;

	if (!psy || !psy->desc || psy->desc->type != POWER_SUPPLY_TYPE_BATTERY)
		return 0;

	if (power_supply_get_property(psy, POWER_SUPPLY_PROP_CAPACITY, &val) == 0 &&
	    val.intval >= 0 && val.intval <= 100) {
		*out_cap = val.intval;
		return 1;
	}

	return 0;
}

static int get_battery_capacity(void)
{
	struct power_supply *psy;
	union power_supply_propval val;
	int cap = -1;

	psy = power_supply_get_by_name("battery");
	if (psy) {
		if (power_supply_get_property(psy, POWER_SUPPLY_PROP_CAPACITY, &val) == 0 &&
		    val.intval >= 0 && val.intval <= 100) {
			cap = val.intval;
		}
		power_supply_put(psy);
		if (cap >= 0)
			return cap;
	}

	if (power_supply_class)
		class_for_each_device(power_supply_class, NULL, &cap, psy_battery_cap_cb);

	return cap;
}

static void auto_stop_evaluate_locked(bool allow_immediate_resume)
{
	int cap;

	if (!auto_stop_enabled) {
		auto_stop_triggered = false;
		charge_stop_sync_locked();
		return;
	}

	cap = get_battery_capacity();
	if (cap < 0)
		return;

	if (cap >= auto_stop_threshold) {
		if (!auto_stop_triggered) {
			auto_stop_triggered = true;
			pr_info("zoya_charge_stop: auto-stop triggered at %d%% (threshold %d%%)\n",
				cap, auto_stop_threshold);
		}
	} else if (allow_immediate_resume ||
		   cap <= auto_stop_threshold - ZOYA_AUTO_STOP_HYSTERESIS) {
		if (auto_stop_triggered) {
			auto_stop_triggered = false;
			pr_info("zoya_charge_stop: auto-stop resumed charging at %d%% (threshold %d%%)\n",
				cap, auto_stop_threshold);
		}
	}

	charge_stop_sync_locked();
}

static void auto_stop_work_fn(struct work_struct *work)
{
	mutex_lock(&zoya_charge_stop_lock);
	auto_stop_evaluate_locked(false);
	mutex_unlock(&zoya_charge_stop_lock);
}

static int charge_stop_psy_notifier(struct notifier_block *nb,
				    unsigned long event, void *data)
{
	struct power_supply *psy = data;

	if (event != PSY_EVENT_PROP_CHANGED)
		return NOTIFY_OK;

	if (psy && psy->desc && psy->desc->type == POWER_SUPPLY_TYPE_BATTERY &&
	    READ_ONCE(auto_stop_enabled)) {
		schedule_work(&auto_stop_work);
	}

	return NOTIFY_OK;
}

static struct notifier_block charge_stop_psy_nb = {
	.notifier_call = charge_stop_psy_notifier,
};

void zoya_charge_stop_set_enabled(bool enabled)
{
	mutex_lock(&zoya_charge_stop_lock);
	manual_override = true;
	manual_stop_enabled = enabled;
	charge_stop_sync_locked();
	mutex_unlock(&zoya_charge_stop_lock);

	pr_info("zoya_charge_stop: manual %s (effective %s)\n",
		enabled ? "enabled" : "disabled",
		zoya_charge_stop_is_enabled() ? "stopped" : "charging");
}
EXPORT_SYMBOL(zoya_charge_stop_set_enabled);

void zoya_charge_stop_set_auto(bool enabled)
{
	mutex_lock(&zoya_charge_stop_lock);
	auto_override = true;
	WRITE_ONCE(auto_stop_enabled, enabled);
	auto_stop_evaluate_locked(true);
	mutex_unlock(&zoya_charge_stop_lock);

	if (!enabled)
		cancel_work_sync(&auto_stop_work);

	pr_info("zoya_charge_stop: auto-stop %s (threshold %d%%)\n",
		enabled ? "enabled" : "disabled", auto_stop_threshold);
}
EXPORT_SYMBOL(zoya_charge_stop_set_auto);

void zoya_charge_stop_set_threshold(int threshold)
{
	if (threshold < ZOYA_AUTO_STOP_MIN_PCT)
		threshold = ZOYA_AUTO_STOP_MIN_PCT;
	else if (threshold > ZOYA_AUTO_STOP_MAX_PCT)
		threshold = ZOYA_AUTO_STOP_MAX_PCT;

	mutex_lock(&zoya_charge_stop_lock);
	threshold_override = true;
	auto_stop_threshold = threshold;
	if (auto_stop_enabled)
		auto_stop_evaluate_locked(true);
	mutex_unlock(&zoya_charge_stop_lock);

	pr_info("zoya_charge_stop: auto-stop threshold set to %d%%\n", threshold);
}
EXPORT_SYMBOL(zoya_charge_stop_set_threshold);

static void charge_stop_init_worker(struct work_struct *work)
{
	char cfg[16] = {0};

	mutex_lock(&zoya_charge_stop_lock);

	if (zoya_manager_is_installed()) {
		if (!threshold_override) {
			auto_stop_threshold = zoya_read_int_config(
				"charge_stop_threshold",
				ZOYA_AUTO_STOP_DEFAULT_PCT,
				ZOYA_AUTO_STOP_MIN_PCT,
				ZOYA_AUTO_STOP_MAX_PCT);
		}

		if (!manual_override &&
		    zoya_read_config("charge_stop", cfg, sizeof(cfg)) > 0 &&
		    cfg[0] == '1') {
			manual_stop_enabled = true;
		}

		memset(cfg, 0, sizeof(cfg));
		if (!auto_override &&
		    zoya_read_config("charge_auto_stop", cfg, sizeof(cfg)) > 0 &&
		    cfg[0] == '1') {
			WRITE_ONCE(auto_stop_enabled, true);
		}
	}

	if (auto_stop_enabled)
		auto_stop_evaluate_locked(true);
	else
		charge_stop_sync_locked();

	mutex_unlock(&zoya_charge_stop_lock);

	pr_info("zoya_charge_stop: boot config evaluated (manual=%d, auto=%d, threshold=%d%%)\n",
		manual_stop_enabled, auto_stop_enabled, auto_stop_threshold);
}

static int __init zoya_charge_stop_init(void)
{
	INIT_DELAYED_WORK(&charge_stop_init_work, charge_stop_init_worker);
	INIT_WORK(&auto_stop_work, auto_stop_work_fn);

	power_supply_reg_notifier(&charge_stop_psy_nb);
	schedule_delayed_work(&charge_stop_init_work, msecs_to_jiffies(20000));

	pr_info("zoya_charge_stop: initialized (IOCTL-only, default disabled)\n");
	return 0;
}

module_init(zoya_charge_stop_init);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Zoya Universal GKI Charge Stop");
