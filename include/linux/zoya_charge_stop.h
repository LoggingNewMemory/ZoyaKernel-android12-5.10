/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * include/linux/zoya_charge_stop.h
 * Zoya Universal GKI Charge Stop / Bypass Charging API
 * Author: Kana Wesley Yamada
 */

#ifndef _ZOYA_CHARGE_STOP_H
#define _ZOYA_CHARGE_STOP_H

#include <linux/power_supply.h>
#include <linux/types.h>

void zoya_charge_stop_set_enabled(bool enabled);
bool zoya_charge_stop_is_enabled(void);
bool zoya_charge_stop_should_clamp(enum power_supply_property psp);

#endif /* _ZOYA_CHARGE_STOP_H */
