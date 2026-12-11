// SPDX-License-Identifier: GPL-3.0-only
// drivers/Kana/kana_dev_identification.c
// ZoyaKernel Developer Identification
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/init.h>
#include <linux/zoya_resetprop.h>

static int __init kana_dev_ident_init(void)
{
	zoya_resetprop("zoyakernel.developer.is", "Kana Wesley Yamada");
	zoya_resetprop("zoya.borisovna.belova", "Если не мы, то кто?");

	return 0;
}

module_init(kana_dev_ident_init);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("ZoyaKernel Developer Identification");