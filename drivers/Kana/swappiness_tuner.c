// SPDX-License-Identifier: GPL-3.0-only
// swappiness_tuner.c
// Swappiness Tuner — Delegated to Raco Engine API
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/init.h>
#include <linux/atomic.h>
#include <linux/workqueue.h>
#include <linux/mm.h>
#include <linux/fs.h>
#include <linux/raco_override.h>
#include <linux/zoyakernel.h>

int swappiness_tuner_val = 30;

extern int vm_swappiness;

// We simply define a callback function that Raco will execute every 5s.
// This actively pushes our value back into vm_swappiness, fighting vendor init!
static void apply_swappiness_cb(void)
{
	// Mandatory: /data must be checked
	if (!zoya_data_is_ready())
		return;

	if (!zoya_is_feature_enabled("swappiness_tuner"))
		return;

	if (zoya_manager_is_installed())
		swappiness_tuner_val = zoya_read_int_config("swappiness", swappiness_tuner_val, 10, 100);

	vm_swappiness = swappiness_tuner_val;
}

void swappiness_tuner_set(int val)
{
	val = clamp(val, 10, 100);
	swappiness_tuner_val = val;
	vm_swappiness = val;
}
EXPORT_SYMBOL(swappiness_tuner_set);

static int __init swappiness_tuner_init(void)
{
	/* Register defence with Raco Engine, awaiting /data check */
	if (raco_register_rc_override(apply_swappiness_cb, "vm.swappiness") == 0) {
		pr_info("swappiness_tuner: Swappiness defence delegated to Raco Engine (awaiting /data)\n");
	} else {
		pr_err("swappiness_tuner: Failed to hook into Raco Framework\n");
	}

	return 0;
}

static void __exit swappiness_tuner_exit(void)
{
	// Unregister the callback from Raco so the Sniper thread does not
	// execute it after this module is freed.
	raco_unregister_rc_override(apply_swappiness_cb);

	pr_info("swappiness_tuner: Swappiness tuner module detached.\n");
}

module_init(swappiness_tuner_init);
module_exit(swappiness_tuner_exit);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Swappiness Tuner — Hooked to Raco Override Engine");
