// SPDX-License-Identifier: GPL-3.0-only
// drivers/Kana/zoya_charge_stop.c
// Zoya Universal GKI Charge Stop — USB POWER_SUPPLY_PROP_ONLINE cutoff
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

/* Active target & clamp state (strictly scoped to one psy + POWER_SUPPLY_PROP_ONLINE) */
static bool clamp_active = false;
static char target_psy_name[64];
static int target_orig_online;
static bool target_presence_reliable = false;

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

	if (!READ_ONCE(clamp_active) ||
	    psp != POWER_SUPPLY_PROP_ONLINE ||
	    !psy || !psy->desc || !psy->desc->name || !val)
		return false;

	spin_lock_irqsave(&clamp_lock, flags);
	if (clamp_active &&
	    strcmp(psy->desc->name, target_psy_name) == 0 &&
	    val->intval > 0) {
		val->intval = 0;
		clamped = true;
	}
	spin_unlock_irqrestore(&clamp_lock, flags);

	return clamped;
}
EXPORT_SYMBOL(zoya_charge_stop_clamp_prop);

static void set_active_clamp(const char *psy_name, int orig_online, bool presence_reliable)
{
	unsigned long flags;

	spin_lock_irqsave(&clamp_lock, flags);
	strlcpy(target_psy_name, psy_name, sizeof(target_psy_name));
	target_orig_online = orig_online;
	target_presence_reliable = presence_reliable;
	WRITE_ONCE(clamp_active, true);
	spin_unlock_irqrestore(&clamp_lock, flags);
}

static bool clear_active_clamp(char *out_name, size_t name_sz,
			       int *out_orig_online, bool *out_presence_reliable)
{
	unsigned long flags;
	bool was_active;

	spin_lock_irqsave(&clamp_lock, flags);
	was_active = clamp_active;
	if (was_active) {
		strlcpy(out_name, target_psy_name, name_sz);
		*out_orig_online = target_orig_online;
		if (out_presence_reliable)
			*out_presence_reliable = target_presence_reliable;
		target_presence_reliable = false;
		WRITE_ONCE(clamp_active, false);
	}
	spin_unlock_irqrestore(&clamp_lock, flags);

	return was_active;
}

static bool is_usb_charger_psy(struct power_supply *psy)
{
	if (!psy || !psy->desc)
		return false;

	if (psy->desc->type == POWER_SUPPLY_TYPE_BATTERY ||
	    psy->desc->type == POWER_SUPPLY_TYPE_WIRELESS)
		return false;

	/* Exclude USB-PD source controllers (e.g. TCPM) which make VOLTAGE_NOW writeable */
	if (power_supply_property_is_writeable(psy, POWER_SUPPLY_PROP_VOLTAGE_NOW) > 0)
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

static int compat_scan_cb(struct device *dev, void *data)
{
	struct power_supply *psy = dev_get_drvdata(dev);
	bool *supported = data;

	if (is_usb_charger_psy(psy) &&
	    power_supply_property_is_writeable(psy, POWER_SUPPLY_PROP_ONLINE) > 0) {
		*supported = true;
		return 1;
	}

	return 0;
}

bool zoya_charge_stop_is_supported(void)
{
	bool supported = false;

	if (!power_supply_class)
		return false;

	class_for_each_device(power_supply_class, NULL, &supported, compat_scan_cb);
	return supported;
}
EXPORT_SYMBOL(zoya_charge_stop_is_supported);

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
	struct power_supply *psy = NULL;

	if (power_supply_class)
		class_for_each_device(power_supply_class, NULL, &psy, find_online_usb_psy_cb);

	return psy;
}

static bool is_charger_physically_present(struct power_supply *psy)
{
	union power_supply_propval val;

	/* Authoritative: if PRESENT is supported, trust it directly */
	if (power_supply_get_property(psy, POWER_SUPPLY_PROP_PRESENT, &val) == 0)
		return val.intval > 0;

	/* Authoritative: if VBUS voltage (uV) is supported, require >= 3.5V */
	if (power_supply_get_property(psy, POWER_SUPPLY_PROP_VOLTAGE_NOW, &val) == 0)
		return val.intval >= 3500000;

	/* Fallback: USB_TYPE != UNKNOWN */
	if (power_supply_get_property(psy, POWER_SUPPLY_PROP_USB_TYPE, &val) == 0)
		return val.intval != POWER_SUPPLY_USB_TYPE_UNKNOWN;

	return false;
}

static void charge_stop_apply_locked(bool stop)
{
	if (stop) {
		struct power_supply *usb;
		union power_supply_propval cur, after, zero = { .intval = 0 };

		if (READ_ONCE(clamp_active))
			return;

		if (!zoya_charge_stop_is_supported()) {
			pr_info("zoya_charge_stop: not supported on this device, skipping\n");
			return;
		}

		usb = get_online_usb_psy();
		if (!usb)
			return;

		if (power_supply_get_property(usb, POWER_SUPPLY_PROP_ONLINE, &cur) == 0 &&
		    cur.intval > 0) {
			if (power_supply_set_property(usb, POWER_SUPPLY_PROP_ONLINE, &zero) == 0 &&
			    power_supply_get_property(usb, POWER_SUPPLY_PROP_ONLINE, &after) == 0 &&
			    after.intval == 0) {
				bool present_after_cut = is_charger_physically_present(usb);

				set_active_clamp(usb->desc->name, cur.intval, present_after_cut);
				pr_info("zoya_charge_stop: cut online on %s (was %d, present_reliable=%d)\n",
					usb->desc->name, cur.intval, present_after_cut);
			} else {
				power_supply_set_property(usb, POWER_SUPPLY_PROP_ONLINE, &cur);
			}
		}

		power_supply_put(usb);
	} else {
		char psy_name[64];
		int orig_online;
		bool presence_reliable = false;

		if (clear_active_clamp(psy_name, sizeof(psy_name),
				       &orig_online, &presence_reliable)) {
			struct power_supply *psy = power_supply_get_by_name(psy_name);

			if (psy) {
				if (presence_reliable && is_charger_physically_present(psy)) {
					union power_supply_propval val = { .intval = orig_online };

					power_supply_set_property(psy, POWER_SUPPLY_PROP_ONLINE, &val);
					pr_info("zoya_charge_stop: restored online on %s -> %d\n",
						psy_name, orig_online);
				} else {
					pr_info("zoya_charge_stop: skipped restore on %s (unplugged or no presence telemetry)\n",
						psy_name);
				}
				power_supply_put(psy);
			}
		}
	}
}

static void charge_stop_sync_locked(void)
{
	bool effective;

	if (!zoya_charge_stop_is_supported()) {
		WRITE_ONCE(zoya_charge_stop_enabled, false);
		return;
	}

	effective = manual_stop_enabled || (auto_stop_enabled && auto_stop_triggered);

	if (effective != zoya_charge_stop_enabled) {
		WRITE_ONCE(zoya_charge_stop_enabled, effective);
		charge_stop_apply_locked(effective);
	} else if (effective && !READ_ONCE(clamp_active)) {
		charge_stop_apply_locked(true);
	}
}

static int battery_cap_cb(struct device *dev, void *data)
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
	int cap = -1;

	if (power_supply_class)
		class_for_each_device(power_supply_class, NULL, &cap, battery_cap_cb);

	return cap;
}

static void auto_stop_evaluate_locked(bool allow_immediate_resume)
{
	int cap;

	if (!auto_stop_enabled || !zoya_charge_stop_is_supported()) {
		auto_stop_triggered = false;
		charge_stop_sync_locked();
		return;
	}

	cap = get_battery_capacity();
	if (cap < 0) {
		pr_info("zoya_charge_stop: unable to read battery capacity\n");
		return;
	}

	if (cap >= auto_stop_threshold) {
		if (!auto_stop_triggered) {
			auto_stop_triggered = true;
			pr_info("zoya_charge_stop: auto-stop triggered at %d%% (threshold %d%%)\n",
				cap, auto_stop_threshold);
		}
	} else if (allow_immediate_resume ||
		   !READ_ONCE(clamp_active) ||
		   cap <= auto_stop_threshold - ZOYA_AUTO_STOP_HYSTERESIS) {
		if (auto_stop_triggered) {
			auto_stop_triggered = false;
			pr_info("zoya_charge_stop: auto-stop resumed charging at %d%% (threshold %d%%)\n",
				cap, auto_stop_threshold);
		}
	}

	charge_stop_sync_locked();
}

static bool check_unplugged_locked(void)
{
	char psy_name[64];
	int orig_online;
	struct power_supply *psy;
	unsigned long flags;
	bool active;
	bool presence_reliable;
	bool unplugged = false;

	spin_lock_irqsave(&clamp_lock, flags);
	active = clamp_active;
	presence_reliable = target_presence_reliable;
	if (active)
		strlcpy(psy_name, target_psy_name, sizeof(psy_name));
	spin_unlock_irqrestore(&clamp_lock, flags);

	if (!active || !presence_reliable)
		return false;

	psy = power_supply_get_by_name(psy_name);
	if (!psy)
		return false;

	if (!is_charger_physically_present(psy)) {
		clear_active_clamp(psy_name, sizeof(psy_name), &orig_online, NULL);
		if (!manual_stop_enabled) {
			auto_stop_triggered = false;
			WRITE_ONCE(zoya_charge_stop_enabled, false);
		}
		unplugged = true;
		pr_info("zoya_charge_stop: %s unplugged, returned to untouched state\n",
			psy_name);
	}

	power_supply_put(psy);
	return unplugged;
}

static void charge_stop_work_fn(struct work_struct *work)
{
	mutex_lock(&zoya_charge_stop_lock);
	if (check_unplugged_locked()) {
		mutex_unlock(&zoya_charge_stop_lock);
		return;
	}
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

	if (READ_ONCE(auto_stop_enabled) ||
	    READ_ONCE(zoya_charge_stop_enabled) ||
	    READ_ONCE(clamp_active)) {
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
	if (!zoya_charge_stop_is_supported()) {
		manual_stop_enabled = false;
		WRITE_ONCE(zoya_charge_stop_enabled, false);
		mutex_unlock(&zoya_charge_stop_lock);
		pr_info("zoya_charge_stop: ignored manual toggle (not supported)\n");
		return;
	}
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
	if (!zoya_charge_stop_is_supported()) {
		WRITE_ONCE(auto_stop_enabled, false);
		auto_stop_triggered = false;
		WRITE_ONCE(zoya_charge_stop_enabled, false);
		mutex_unlock(&zoya_charge_stop_lock);
		pr_info("zoya_charge_stop: ignored auto toggle (not supported)\n");
		return;
	}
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
	if (auto_stop_enabled && zoya_charge_stop_is_supported())
		auto_stop_evaluate_locked(true);
	mutex_unlock(&zoya_charge_stop_lock);

	pr_info("zoya_charge_stop: auto-stop threshold set to %d%%\n", threshold);
}
EXPORT_SYMBOL(zoya_charge_stop_set_threshold);

static void charge_stop_init_worker(struct work_struct *work)
{
	char cfg[16] = {0};
	bool supported;

	mutex_lock(&zoya_charge_stop_lock);

	supported = zoya_charge_stop_is_supported();
	if (!supported) {
		mutex_unlock(&zoya_charge_stop_lock);
		pr_info("zoya_charge_stop: device not supported, disabled\n");
		return;
	}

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

	pr_info("zoya_charge_stop: boot config evaluated (supported=1, manual=%d, auto=%d, threshold=%d%%)\n",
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
