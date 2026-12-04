// SPDX-License-Identifier: GPL-3.0-only
// drivers/Kana/zoya_zram.c
// Zoya ZRAM Enforcer — forces zstd comp_algorithm
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/mm.h>
#include <linux/raco_override.h>
#include <linux/zoyakernel.h>

bool zoya_zram_enabled = true;

void zoya_zram_set_enabled(bool enabled);

static void zoya_zram_apply_tweaks(bool enable)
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

	if (!zoya_zram_enabled)
		return;

	if (!zoya_is_feature_enabled("zoya_zram")) {
		zoya_zram_set_enabled(false);
		pr_info("zoya_zram: disabled via Manager config\n");
		return;
	}

	zoya_zram_apply_tweaks(true);
}

void zoya_zram_set_enabled(bool enabled)
{
	zoya_zram_enabled = enabled;
	zoya_zram_apply_tweaks(enabled);
}
EXPORT_SYMBOL(zoya_zram_set_enabled);

static int __init zoya_zram_init(void)
{
	int err;

	err = raco_register_rc_override(set_zram_to_zstd, "zoya_zram_flag");
	if (err) {
		pr_err("zoya_zram: Failed to register with Raco!\n");
	} else {
		pr_info("zoya_zram: standing by for /data initialization\n");
	}

	return 0;
}
late_initcall(zoya_zram_init);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Enforce zstd as default ZRAM and ZRAM Tweaks");

