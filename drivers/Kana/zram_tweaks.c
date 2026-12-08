// SPDX-License-Identifier: GPL-3.0-only
// drivers/Kana/zram_tweaks.c
// ZRAM Tweaks — forces zstd comp_algorithm and page-cluster/vma_ra tweaks
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/mm.h>
#include <linux/raco_override.h>
#include <linux/zoyakernel.h>

bool zram_tweaks_enabled = true;

void zram_tweaks_set_enabled(bool enabled);

static void zram_tweaks_apply(bool enable)
{
	struct file *filp;
	loff_t pos;

	if (enable) {
		WRITE_ONCE(page_cluster, 0);

		filp = filp_open("/sys/kernel/mm/swap/vma_ra_enabled", O_WRONLY, 0);
		if (!IS_ERR(filp)) {
			pos = 0;
			kernel_write(filp, "true\n", 5, &pos);
			filp_close(filp, NULL);
		}
	} else {
		WRITE_ONCE(page_cluster, 3);

		filp = filp_open("/sys/kernel/mm/swap/vma_ra_enabled", O_WRONLY, 0);
		if (!IS_ERR(filp)) {
			pos = 0;
			kernel_write(filp, "false\n", 6, &pos);
			filp_close(filp, NULL);
		}
	}
}

static void set_zram_to_zstd(void)
{
	// Mandatory: /data must be checked
	if (!zoya_data_is_ready())
		return;

	if (!zram_tweaks_enabled)
		return;

	if (!zoya_is_feature_enabled("zram_tweaks")) {
		zram_tweaks_set_enabled(false);
		pr_info("zram_tweaks: disabled via Manager config\n");
		return;
	}

	zram_tweaks_apply(true);
}

void zram_tweaks_set_enabled(bool enabled)
{
	zram_tweaks_enabled = enabled;
	zram_tweaks_apply(enabled);
}
EXPORT_SYMBOL(zram_tweaks_set_enabled);

static int __init zram_tweaks_init(void)
{
	int err;

	err = raco_register_rc_override(set_zram_to_zstd, "zram_tweaks_flag");
	if (err) {
		pr_err("zram_tweaks: Failed to register with Raco!\n");
	} else {
		pr_info("zram_tweaks: standing by for /data initialization\n");
	}

	return 0;
}
late_initcall(zram_tweaks_init);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Enforce zstd as default ZRAM and ZRAM Tweaks");
