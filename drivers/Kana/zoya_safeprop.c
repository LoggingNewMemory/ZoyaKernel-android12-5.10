// SPDX-License-Identifier: GPL-3.0-only
// See the codes for the props used by spoofing

#include <linux/module.h>
#include <linux/init.h>
#include <linux/zoya_setprop.h>

static int __init zoya_safeprop_init(void)
{
    zoya_setprop("ro.boot.verifiedbootstate", "green");
    zoya_setprop("ro.boot.veritymode", "enforcing");
    zoya_setprop("vendor.boot.vbmeta.device_state", "locked");
    zoya_setprop("ro.crypto.state", "encrypted");
    zoya_setprop("ro.secureboot.lockstate", "locked");
    zoya_setprop("ro.boot.flash.locked", "1");
    zoya_setprop("ro.boot.vbmeta.device_state", "locked");
    zoya_setprop("ro.boot.selinux", "enforcing");
    zoya_setprop("sys.oem_unlock_allowed", "0");
    zoya_setprop("ro.boot.veritymode.managed", "yes");
    zoya_setprop("ro.boot.realmebootstate", "green");
    zoya_setprop("ro.boot.warranty_bit", "0");
    zoya_setprop("ro.vendor.boot.warranty_bit", "0");
    zoya_setprop("ro.vendor.warranty_bit", "0");
    zoya_setprop("ro.warranty_bit", "0");
    zoya_setprop("ro.boot.realme.lockstate", "1");
    zoya_setprop("vendor.boot.verifiedbootstate", "green");

    return 0;
}

module_init(zoya_safeprop_init);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Spoof some props for reduced root detection");