// SPDX-License-Identifier: GPL-3.0-only
// zoya_swappiness_tuner.c
// Zoya Swappiness Tuner — Delegated to Raco Engine API
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/init.h>
#include <linux/atomic.h>
#include <linux/workqueue.h>
#include <linux/mm.h>
#include <linux/fs.h>
#include <linux/raco_override.h>
#include <linux/zoyakernel.h>

int zoya_swappiness_val = 30;

extern int vm_swappiness;

// We simply define a callback function that Raco will execute every 5s.
// This actively pushes our value back into vm_swappiness, fighting vendor init!
static void apply_swappiness_cb(void)
{
	// Mandatory: /data must be checked
	if (!zoya_data_is_ready())
		return;

	if (!zoya_is_feature_enabled("zoya_swappiness"))
		return;

	if (zoya_manager_is_installed())
		zoya_swappiness_val = zoya_read_int_config("swappiness", zoya_swappiness_val, 10, 100);

	vm_swappiness = zoya_swappiness_val;
}

void zoya_set_swappiness(int val)
{
	zoya_swappiness_val = val;
	vm_swappiness = val;
}
EXPORT_SYMBOL(zoya_set_swappiness);

static int __init zoya_swap_init(void)
{
	/* Register defence with Raco Engine, awaiting /data check */
	if (raco_register_rc_override(apply_swappiness_cb, "vm.swappiness") == 0) {
		pr_info("zoya_swappiness: Swappiness defence delegated to Raco Engine (awaiting /data)\n");
	} else {
		pr_err("zoya_swappiness: Failed to hook into Raco Framework\n");
	}

	return 0;
}

static void __exit zoya_swap_exit(void)
{
	// Unregister the callback from Raco so the Sniper thread does not
// execute it after this module is freed.
	raco_unregister_rc_override(apply_swappiness_cb);

	pr_info("zoya_swappiness: Swappiness tuner module detached.\n");
}

module_init(zoya_swap_init);
module_exit(zoya_swap_exit);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Zoya Swappiness Tuner — Hooked to Raco Override Engine");