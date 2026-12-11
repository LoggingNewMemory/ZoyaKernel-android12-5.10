// SPDX-License-Identifier: GPL-3.0-only
// drivers/Kana/zoya_charge_stop.c
// Zoya Universal GKI Charge Stop — Bypass-first power_supply class hook
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/mutex.h>
#include <linux/power_supply.h>
#include <linux/proc_fs.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <linux/zoya_charge_stop.h>
#include <linux/zoyakernel.h>
#include "IOCTL_Library.h"

#define ZOYA_MAX_SAVED_PROPS  32

struct zoya_saved_prop {
	char psy_name[64];
	enum power_supply_property psp;
	int orig_val;
	bool valid;
};

bool zoya_charge_stop_enabled = false;
static bool zoya_charge_stop_use_icl = false;
static bool zoya_charge_stop_use_online = false;
static bool manual_override = false;
static DEFINE_MUTEX(zoya_charge_stop_lock);

static struct zoya_saved_prop saved_props[ZOYA_MAX_SAVED_PROPS];
static int saved_prop_count = 0;

static struct delayed_work charge_stop_init_work;
static struct proc_dir_entry *charge_stop_proc;

bool zoya_charge_stop_is_enabled(void)
{
	return READ_ONCE(zoya_charge_stop_enabled);
}
EXPORT_SYMBOL(zoya_charge_stop_is_enabled);

bool zoya_charge_stop_should_clamp(enum power_supply_property psp)
{
	if (!READ_ONCE(zoya_charge_stop_enabled))
		return false;

	if (psp == POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT ||
	    psp == POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX)
		return true;

	if (READ_ONCE(zoya_charge_stop_use_icl) &&
	    psp == POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT)
		return true;

	if (READ_ONCE(zoya_charge_stop_use_online) &&
	    psp == POWER_SUPPLY_PROP_ONLINE)
		return true;

	return false;
}
EXPORT_SYMBOL(zoya_charge_stop_should_clamp);

static void save_orig_prop(const char *psy_name, enum power_supply_property psp, int val)
{
	int i;

	if (val <= 0)
		return;

	for (i = 0; i < saved_prop_count; i++) {
		if (saved_props[i].valid &&
		    saved_props[i].psp == psp &&
		    strcmp(saved_props[i].psy_name, psy_name) == 0)
			return;
	}

	if (saved_prop_count < ZOYA_MAX_SAVED_PROPS) {
		strlcpy(saved_props[saved_prop_count].psy_name, psy_name,
			sizeof(saved_props[0].psy_name));
		saved_props[saved_prop_count].psp = psp;
		saved_props[saved_prop_count].orig_val = val;
		saved_props[saved_prop_count].valid = true;
		saved_prop_count++;
	}
}

enum psy_stop_stage {
	STAGE_CC = 0,
	STAGE_ICL,
	STAGE_ONLINE,
};

struct psy_apply_ctx {
	enum psy_stop_stage stage;
	int applied;
};

static void try_zero_psy_prop(struct power_supply *psy,
			      enum power_supply_property psp,
			      struct psy_apply_ctx *ctx)
{
	union power_supply_propval cur, after, zero = { .intval = 0 };

	if (power_supply_property_is_writeable(psy, psp) <= 0)
		return;

	/* Skip supplies that are inactive, already 0, or return negative error codes (e.g. -EOPNOTSUPP) */
	if (power_supply_get_property(psy, psp, &cur) != 0 || cur.intval <= 0)
		return;

	save_orig_prop(psy->desc->name, psp, cur.intval);

	if (power_supply_set_property(psy, psp, &zero) != 0)
		return;

	/* Verify the vendor driver actually accepted 0 (not clamped to a hardware floor) */
	if (power_supply_get_property(psy, psp, &after) != 0 || after.intval != 0)
		return;

	pr_info("zoya_charge_stop: stage %d zeroed %s prop %d (was %d)\n",
		ctx->stage + 1, psy->desc->name, psp, cur.intval);
	ctx->applied++;
}

static int psy_stop_cb(struct device *dev, void *data)
{
	struct power_supply *psy = dev_get_drvdata(dev);
	struct psy_apply_ctx *ctx = data;

	if (!psy || !psy->desc || !psy->desc->name)
		return 0;

	switch (ctx->stage) {
	case STAGE_CC:
		try_zero_psy_prop(psy, POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT, ctx);
		try_zero_psy_prop(psy, POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX, ctx);
		break;
	case STAGE_ICL:
		try_zero_psy_prop(psy, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT, ctx);
		break;
	case STAGE_ONLINE:
		if (psy->desc->type != POWER_SUPPLY_TYPE_BATTERY)
			try_zero_psy_prop(psy, POWER_SUPPLY_PROP_ONLINE, ctx);
		break;
	}

	return 0;
}

static void charge_stop_apply_locked(bool stop)
{
	if (stop) {
		struct psy_apply_ctx ctx = { .stage = STAGE_CC, .applied = 0 };

		if (power_supply_class) {
			/* Stage 1: Bypass-first (CONSTANT_CHARGE_CURRENT* = 0) */
			class_for_each_device(power_supply_class, NULL, &ctx, psy_stop_cb);

			/* Stage 2: INPUT_CURRENT_LIMIT = 0 if charge current was unsupported/clamped */
			if (ctx.applied == 0) {
				WRITE_ONCE(zoya_charge_stop_use_icl, true);
				ctx.stage = STAGE_ICL;
				class_for_each_device(power_supply_class, NULL, &ctx, psy_stop_cb);
			}

			/* Stage 3: POWER_SUPPLY_PROP_ONLINE = 0 if current limits are hardware-floored */
			if (ctx.applied == 0) {
				WRITE_ONCE(zoya_charge_stop_use_online, true);
				ctx.stage = STAGE_ONLINE;
				class_for_each_device(power_supply_class, NULL, &ctx, psy_stop_cb);
			}
		}
	} else {
		int i;

		WRITE_ONCE(zoya_charge_stop_use_icl, false);
		WRITE_ONCE(zoya_charge_stop_use_online, false);

		/* Restore saved power_supply properties */
		for (i = 0; i < saved_prop_count; i++) {
			struct power_supply *psy;
			union power_supply_propval val;

			if (!saved_props[i].valid)
				continue;

			psy = power_supply_get_by_name(saved_props[i].psy_name);
			if (psy) {
				val.intval = saved_props[i].orig_val;
				power_supply_set_property(psy, saved_props[i].psp, &val);
				power_supply_put(psy);
			}
		}
		saved_prop_count = 0;
	}
}

void zoya_charge_stop_set_enabled(bool enabled)
{
	mutex_lock(&zoya_charge_stop_lock);
	manual_override = true;
	WRITE_ONCE(zoya_charge_stop_enabled, enabled);
	charge_stop_apply_locked(enabled);
	mutex_unlock(&zoya_charge_stop_lock);

	pr_info("zoya_charge_stop: %s\n", enabled ? "enabled" : "disabled");
}
EXPORT_SYMBOL(zoya_charge_stop_set_enabled);

static ssize_t charge_stop_proc_read(struct file *file, char __user *buf,
				     size_t count, loff_t *ppos)
{
	char out[4];
	int len;

	len = snprintf(out, sizeof(out), "%d\n", zoya_charge_stop_is_enabled() ? 1 : 0);
	return simple_read_from_buffer(buf, count, ppos, out, len);
}

static ssize_t charge_stop_proc_write(struct file *file, const char __user *buf,
				      size_t count, loff_t *ppos)
{
	char kbuf[8] = {0};
	size_t len = min(count, sizeof(kbuf) - 1);

	if (copy_from_user(kbuf, buf, len))
		return -EFAULT;

	if (kbuf[0] == '1')
		zoya_charge_stop_set_enabled(true);
	else if (kbuf[0] == '0')
		zoya_charge_stop_set_enabled(false);
	else
		return -EINVAL;

	return count;
}

static const struct proc_ops charge_stop_proc_ops = {
	.proc_read  = charge_stop_proc_read,
	.proc_write = charge_stop_proc_write,
	.proc_lseek = default_llseek,
};

static void charge_stop_init_worker(struct work_struct *work)
{
	char cfg[16] = {0};
	bool should_enable = false;

	mutex_lock(&zoya_charge_stop_lock);
	if (manual_override) {
		mutex_unlock(&zoya_charge_stop_lock);
		return;
	}

	/* Default OFF unless /data/ZoyaKernel/charge_stop explicitly says '1' */
	if (zoya_manager_is_installed() &&
	    zoya_read_config("charge_stop", cfg, sizeof(cfg)) > 0 &&
	    cfg[0] == '1') {
		should_enable = true;
	}

	if (should_enable) {
		WRITE_ONCE(zoya_charge_stop_enabled, true);
		charge_stop_apply_locked(true);
	}
	mutex_unlock(&zoya_charge_stop_lock);

	pr_info("zoya_charge_stop: boot config evaluated (%s)\n",
		should_enable ? "enabled" : "disabled");
}

static int __init zoya_charge_stop_init(void)
{
	INIT_DELAYED_WORK(&charge_stop_init_work, charge_stop_init_worker);

	charge_stop_proc = proc_create("zoya_charge_stop", 0644, NULL, &charge_stop_proc_ops);
	schedule_delayed_work(&charge_stop_init_work, msecs_to_jiffies(20000));

	pr_info("zoya_charge_stop: initialized (default disabled)\n");
	return 0;
}

static void __exit zoya_charge_stop_exit(void)
{
	cancel_delayed_work_sync(&charge_stop_init_work);
	if (charge_stop_proc)
		proc_remove(charge_stop_proc);

	mutex_lock(&zoya_charge_stop_lock);
	if (zoya_charge_stop_enabled) {
		WRITE_ONCE(zoya_charge_stop_enabled, false);
		charge_stop_apply_locked(false);
	}
	mutex_unlock(&zoya_charge_stop_lock);

	pr_info("zoya_charge_stop: unloaded\n");
}

module_init(zoya_charge_stop_init);
module_exit(zoya_charge_stop_exit);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Zoya Universal GKI Charge Stop / Bypass Charging");
