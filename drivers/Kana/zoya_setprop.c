// SPDX-License-Identifier: GPL-3.0-only
// drivers/misc/zoya_setprop.c
// Zoya Setprop Engine - Inject Android properties from kernel
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/kmod.h>
#include <linux/slab.h>
#include <linux/workqueue.h>
#include <linux/string.h>
#include <linux/fs.h>
#include <linux/zoya_setprop.h>

extern void ksu_zoya_add_prop(const char *prop, const char *val);

/**
 * zoya_setprop - Queues an Android property injection
 * @prop: Property name
 * @val: Property value
 * * Injects it securely by passing it to KernelSU's init.rc hook,
 * which instructs Android init to naturally set the property during boot.
 */
int zoya_setprop(const char *prop, const char *val)
{
	if (!prop || !val)
		return -EINVAL;

	/* Hook directly into KernelSU's internal init.rc stream proxy */
	ksu_zoya_add_prop(prop, val);
	
	pr_info("zoya_setprop: Property hooked into KernelSU -> %s = %s\n", prop, val);

	return 0;
}
EXPORT_SYMBOL_GPL(zoya_setprop);

static int __init zoya_setprop_init(void)
{
	pr_info("zoya_setprop: Android Property Injection API initialized.\n");
	return 0;
}
late_initcall(zoya_setprop_init);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Zoya Android Property Injector");