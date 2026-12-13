// SPDX-License-Identifier: GPL-3.0-only
// drivers/Kana/zoya_charge_stop.c
// Zoya Universal GKI Charge Stop — Pure GKI power_supply API
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/device.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/power_supply.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/workqueue.h>
#include <linux/zoya_charge_stop.h>
#include <linux/zoyakernel.h>
#include "IOCTL_Library.h"

#define ZOYA_AUTO_STOP_MIN_PCT     80
#define ZOYA_AUTO_STOP_MAX_PCT     95
#define ZOYA_AUTO_STOP_DEFAULT_PCT 80
#define ZOYA_AUTO_STOP_HYSTERESIS  5

bool zoya_charge_stop_enabled = false;
static bool manual_stop_enabled = false;
static bool auto_stop_enabled = false;
static int auto_stop_threshold = ZOYA_AUTO_STOP_DEFAULT_PCT;
static bool auto_stop_triggered = false;

static bool manual_override = false;
static bool auto_override = false;
static bool threshold_override = false;

static DEFINE_MUTEX(zoya_charge_stop_lock);
static DEFINE_SPINLOCK(clamp_lock);

/* Active target & clamp state (strictly scoped to one psy + one psp) */
static bool clamp_active = false;
static char target_psy_name[64];
static enum power_supply_property target_psp;
static int target_orig_val;
static int target_stop_val;
static bool target_is_min_floor;

static struct delayed_work charge_stop_init_work;
static struct work_struct charge_stop_work;

bool zoya_charge_stop_is_enabled(void)
{
	return READ_ONCE(zoya_charge_stop_enabled);
}
EXPORT_SYMBOL(zoya_charge_stop_is_enabled);

bool zoya_charge_stop_clamp_prop(struct power_supply *psy,
				 enum power_supply_property psp,
				 union power_supply_propval *val)
{
	unsigned long flags;
	bool clamped = false;

	if (!READ_ONCE(clamp_active) || !psy || !psy->desc || !psy->desc->name || !val)
		return false;

	spin_lock_irqsave(&clamp_lock, flags);
	if (clamp_active &&
	    target_psp == psp &&
	    strcmp(psy->desc->name, target_psy_name) == 0) {
		if (target_is_min_floor) {
			if (val->intval < target_stop_val) {
				val->intval = target_stop_val;
				clamped = true;
			}
		} else {
			if (val->intval > target_stop_val) {
				val->intval = target_stop_val;
				clamped = true;
			}
		}
	}
	spin_unlock_irqrestore(&clamp_lock, flags);

	return clamped;
}
EXPORT_SYMBOL(zoya_charge_stop_clamp_prop);

static void set_active_clamp(const char *psy_name, enum power_supply_property psp,
			     int orig_val, int stop_val, bool is_min_floor)
{
	unsigned long flags;

	spin_lock_irqsave(&clamp_lock, flags);
	strlcpy(target_psy_name, psy_name, sizeof(target_psy_name));
	target_psp = psp;
	target_orig_val = orig_val;
	target_stop_val = stop_val;
	target_is_min_floor = is_min_floor;
	WRITE_ONCE(clamp_active, true);
	spin_unlock_irqrestore(&clamp_lock, flags);
}

static bool clear_active_clamp(char *out_name, size_t name_sz,
			       enum power_supply_property *out_psp,
			       int *out_orig_val)
{
	unsigned long flags;
	bool was_active;

	spin_lock_irqsave(&clamp_lock, flags);
	was_active = clamp_active;
	if (was_active) {
		strlcpy(out_name, target_psy_name, name_sz);
		*out_psp = target_psp;
		*out_orig_val = target_orig_val;
		WRITE_ONCE(clamp_active, false);
	}
	spin_unlock_irqrestore(&clamp_lock, flags);

	return was_active;
}

static int find_battery_psy_cb(struct device *dev, void *data)
{
	struct power_supply *psy = dev_get_drvdata(dev);
	struct power_supply **out = data;

	if (!psy || !psy->desc || !psy->desc->name ||
	    psy->desc->type != POWER_SUPPLY_TYPE_BATTERY)
		return 0;

	*out = power_supply_get_by_name(psy->desc->name);
	return *out ? 1 : 0;
}

static struct power_supply *get_battery_psy(void)
{
	struct power_supply *psy;

	psy = power_supply_get_by_name("battery");
	if (psy)
		return psy;

	if (power_supply_class)
		class_for_each_device(power_supply_class, NULL, &psy, find_battery_psy_cb);

	return psy;
}

static bool try_zero_prop(struct power_supply *psy, enum power_supply_property psp)
{
	union power_supply_propval cur, after, zero = { .intval = 0 };

	if (!psy || !psy->desc || !psy->desc->name)
		return false;

	if (power_supply_property_is_writeable(psy, psp) <= 0)
		return false;

	if (power_supply_get_property(psy, psp, &cur) != 0 || cur.intval <= 0)
		return false;

	if (power_supply_set_property(psy, psp, &zero) != 0)
		return false;

	if (power_supply_get_property(psy, psp, &after) == 0 && after.intval == 0) {
		set_active_clamp(psy->desc->name, psp, cur.intval, 0, false);
		pr_info("zoya_charge_stop: stopped via %s prop=%d (orig=%d -> 0)\n",
			psy->desc->name, psp, cur.intval);
		return true;
	}

	/* Driver ignored or clamped away from 0; restore original value */
	power_supply_set_property(psy, psp, &cur);
	return false;
}

static bool try_charge_control_limit_max(struct power_supply *bat)
{
	union power_supply_propval cur, limit_max, target, after;

	if (!bat || !bat->desc || !bat->desc->name)
		return false;

	if (power_supply_property_is_writeable(bat, POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT) <= 0)
		return false;

	if (power_supply_get_property(bat, POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT_MAX,
				      &limit_max) != 0 || limit_max.intval <= 0)
		return false;

	if (power_supply_get_property(bat, POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT, &cur) != 0 ||
	    cur.intval < 0)
		return false;

	target.intval = limit_max.intval;
	if (power_supply_set_property(bat, POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT,
				      &target) != 0) {
		if (limit_max.intval <= 1)
			return false;
		/* Some QTI drivers expose num_thermal_levels as MAX, valid max index is MAX - 1 */
		target.intval = limit_max.intval - 1;
		if (power_supply_set_property(bat, POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT,
					      &target) != 0)
			return false;
	}

	if (power_supply_get_property(bat, POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT, &after) == 0 &&
	    after.intval == target.intval) {
		set_active_clamp(bat->desc->name, POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT,
				 cur.intval, target.intval, true);
		pr_info("zoya_charge_stop: stopped via %s charge_control_limit (orig=%d -> %d)\n",
			bat->desc->name, cur.intval, target.intval);
		return true;
	}

	power_supply_set_property(bat, POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT, &cur);
	return false;
}

static bool is_usb_charger_psy(struct power_supply *psy)
{
	if (!psy || !psy->desc || !psy->desc->name)
		return false;

	/* Never touch USB-C UCSI/TCPM source or PD protocol supplies */
	if (strncmp(psy->desc->name, "ucsi-", 5) == 0 ||
	    strncmp(psy->desc->name, "tcpm-", 5) == 0)
		return false;

	if (psy->desc->type == POWER_SUPPLY_TYPE_USB_PD ||
	    psy->desc->type == POWER_SUPPLY_TYPE_USB_PD_DRP)
		return false;

	if (psy->desc->num_usb_types > 0)
		return true;

	switch (psy->desc->type) {
	case POWER_SUPPLY_TYPE_USB:
	case POWER_SUPPLY_TYPE_USB_DCP:
	case POWER_SUPPLY_TYPE_USB_CDP:
	case POWER_SUPPLY_TYPE_USB_ACA:
	case POWER_SUPPLY_TYPE_USB_TYPE_C:
		return true;
	default:
		return false;
	}
}

static int find_online_usb_psy_cb(struct device *dev, void *data)
{
	struct power_supply *psy = dev_get_drvdata(dev);
	struct power_supply **out = data;
	union power_supply_propval cur;

	if (!psy || !psy->desc || !psy->desc->name)
		return 0;

	if (!is_usb_charger_psy(psy))
		return 0;

	if (power_supply_property_is_writeable(psy, POWER_SUPPLY_PROP_ONLINE) <= 0)
		return 0;

	if (power_supply_get_property(psy, POWER_SUPPLY_PROP_ONLINE, &cur) != 0 ||
	    cur.intval <= 0)
		return 0;

	*out = power_supply_get_by_name(psy->desc->name);
	return *out ? 1 : 0;
}

static struct power_supply *get_online_usb_psy(void)
{
	struct power_supply *psy;
	union power_supply_propval cur;

	psy = power_supply_get_by_name("usb");
	if (psy) {
		if (is_usb_charger_psy(psy) &&
		    power_supply_property_is_writeable(psy, POWER_SUPPLY_PROP_ONLINE) > 0 &&
		    power_supply_get_property(psy, POWER_SUPPLY_PROP_ONLINE, &cur) == 0 &&
		    cur.intval > 0)
			return psy;
		power_supply_put(psy);
	}

	psy = NULL;
	if (power_supply_class)
		class_for_each_device(power_supply_class, NULL, &psy, find_online_usb_psy_cb);

	return psy;
}

static void charge_stop_apply_locked(bool stop)
{
	struct power_supply *bat = NULL;
	struct power_supply *usb = NULL;

	if (stop) {
		if (READ_ONCE(clamp_active))
			return;

		bat = get_battery_psy();
		usb = power_supply_get_by_name("usb");

		/*
		 * 1. battery CONSTANT_CHARGE_CURRENT / CONSTANT_CHARGE_CURRENT_MAX = 0
		 * 2. battery / usb INPUT_CURRENT_LIMIT = 0
		 * 3. battery CHARGE_CONTROL_LIMIT = CHARGE_CONTROL_LIMIT_MAX (Qualcomm QTI GKI)
		 * 4. active USB charger ONLINE = 0 (last-resort fallback, e.g. MediaTek)
		 */
		if (bat && (try_zero_prop(bat, POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT) ||
			    try_zero_prop(bat, POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX) ||
			    try_zero_prop(bat, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT)))
			goto out_put;

		if (usb && try_zero_prop(usb, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT))
			goto out_put;

		if (bat && try_charge_control_limit_max(bat))
			goto out_put;

		if (usb) {
			power_supply_put(usb);
			usb = NULL;
		}
		usb = get_online_usb_psy();
		if (usb && try_zero_prop(usb, POWER_SUPPLY_PROP_ONLINE))
			goto out_put;

		pr_info("zoya_charge_stop: no supported GKI charge-stop property found\n");

out_put:
		if (usb)
			power_supply_put(usb);
		if (bat)
			power_supply_put(bat);
	} else {
		char psy_name[64];
		enum power_supply_property psp;
		int orig_val;

		if (clear_active_clamp(psy_name, sizeof(psy_name), &psp, &orig_val)) {
			struct power_supply *psy = power_supply_get_by_name(psy_name);

			if (psy) {
				union power_supply_propval val = { .intval = orig_val };

				power_supply_set_property(psy, psp, &val);
				power_supply_put(psy);
				pr_info("zoya_charge_stop: restored %s prop=%d -> %d\n",
					psy_name, psp, orig_val);
			}
		}
	}
}

static void charge_stop_sync_locked(void)
{
	bool effective = manual_stop_enabled || (auto_stop_enabled && auto_stop_triggered);

	if (effective != zoya_charge_stop_enabled) {
		WRITE_ONCE(zoya_charge_stop_enabled, effective);
		charge_stop_apply_locked(effective);
	} else if (effective && !READ_ONCE(clamp_active)) {
		/* Engage once charger becomes active (e.g. plugged in after enabling) */
		charge_stop_apply_locked(true);
	}
}

static int get_battery_capacity(void)
{
	struct power_supply *bat;
	union power_supply_propval val;
	int cap = -1;

	bat = get_battery_psy();
	if (!bat)
		return -1;

	if (power_supply_get_property(bat, POWER_SUPPLY_PROP_CAPACITY, &val) == 0 &&
	    val.intval >= 0 && val.intval <= 100)
		cap = val.intval;

	power_supply_put(bat);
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

static void charge_stop_work_fn(struct work_struct *work)
{
	mutex_lock(&zoya_charge_stop_lock);
	if (auto_stop_enabled)
		auto_stop_evaluate_locked(false);
	else
		charge_stop_sync_locked();
	mutex_unlock(&zoya_charge_stop_lock);
}

static int charge_stop_psy_notifier(struct notifier_block *nb,
				    unsigned long event, void *data)
{
	struct power_supply *psy = data;

	if (event != PSY_EVENT_PROP_CHANGED || !psy || !psy->desc)
		return NOTIFY_OK;

	if (psy->desc->type == POWER_SUPPLY_TYPE_BATTERY &&
	    READ_ONCE(auto_stop_enabled)) {
		schedule_work(&charge_stop_work);
	} else if (psy->desc->type != POWER_SUPPLY_TYPE_BATTERY &&
		   READ_ONCE(zoya_charge_stop_enabled) &&
		   !READ_ONCE(clamp_active)) {
		schedule_work(&charge_stop_work);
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

	if (!enabled && !zoya_charge_stop_is_enabled())
		cancel_work_sync(&charge_stop_work);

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
	INIT_WORK(&charge_stop_work, charge_stop_work_fn);

	power_supply_reg_notifier(&charge_stop_psy_nb);
	schedule_delayed_work(&charge_stop_init_work, msecs_to_jiffies(20000));

	pr_info("zoya_charge_stop: initialized (IOCTL-only, default disabled)\n");
	return 0;
}

module_init(zoya_charge_stop_init);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Zoya Universal GKI Charge Stop");
