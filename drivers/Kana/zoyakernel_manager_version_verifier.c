// SPDX-License-Identifier: GPL-3.0-only
// drivers/Kana/zoyakernel_manager_version_verifier.c
// ZoyaKernel Manager Version Verifier
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/init.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>

#define ZOYAKERNEL_MANAGER_VERSION "2.0"

static int zoyakernel_manager_version_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%s\n", ZOYAKERNEL_MANAGER_VERSION);
	return 0;
}

static int __init zoyakernel_manager_version_init(void)
{
	struct proc_dir_entry *entry;

	entry = proc_create_single("zoyakernel_manager_version", 0444, NULL, zoyakernel_manager_version_show);
	if (!entry) {
		pr_err("zoyakernel_manager_version: Failed to create /proc/zoyakernel_manager_version\n");
		return -ENOMEM;
	}

	pr_info("zoyakernel_manager_version: Initialized. Supported Manager Version: %s\n", ZOYAKERNEL_MANAGER_VERSION);
	return 0;
}

static void __exit zoyakernel_manager_version_exit(void)
{
	remove_proc_entry("zoyakernel_manager_version", NULL);
}

module_init(zoyakernel_manager_version_init);
module_exit(zoyakernel_manager_version_exit);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("ZoyaKernel Manager Version Verifier");
