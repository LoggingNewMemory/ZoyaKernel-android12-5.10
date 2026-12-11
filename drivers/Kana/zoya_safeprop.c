// SPDX-License-Identifier: GPL-3.0-only
// See the codes for the props used by spoofing

#include <linux/module.h>
#include <linux/init.h>
#include <linux/zoya_resetprop.h>

static int __init zoya_safeprop_init(void)
{
    zoya_resetprop("ro.boot.verifiedbootstate", "green");
    zoya_resetprop("ro.boot.veritymode", "enforcing");
    zoya_resetprop("vendor.boot.vbmeta.device_state", "locked");
    zoya_resetprop("ro.crypto.state", "encrypted");
    zoya_resetprop("ro.secureboot.lockstate", "locked");
    zoya_resetprop("ro.boot.flash.locked", "1");
    zoya_resetprop("ro.boot.vbmeta.device_state", "locked");
    zoya_resetprop("ro.boot.selinux", "enforcing");
    zoya_resetprop("sys.oem_unlock_allowed", "0");
    zoya_resetprop("ro.boot.veritymode.managed", "yes");
    zoya_resetprop("ro.boot.realmebootstate", "green");
    zoya_resetprop("ro.boot.warranty_bit", "0");
    zoya_resetprop("ro.vendor.boot.warranty_bit", "0");
    zoya_resetprop("ro.vendor.warranty_bit", "0");
    zoya_resetprop("ro.warranty_bit", "0");
    zoya_resetprop("ro.boot.realme.lockstate", "1");
    zoya_resetprop("vendor.boot.verifiedbootstate", "green");

    return 0;
}

module_init(zoya_safeprop_init);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Spoof some props for reduced root detection");