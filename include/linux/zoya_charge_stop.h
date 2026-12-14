/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * include/linux/zoya_charge_stop.h
 * Zoya Universal GKI Charge Stop API
 * Author: Kana Wesley Yamada
 */

#ifndef _ZOYA_CHARGE_STOP_H
#define _ZOYA_CHARGE_STOP_H

#include <linux/power_supply.h>
#include <linux/types.h>

void zoya_charge_stop_set_enabled(bool enabled);
void zoya_charge_stop_set_auto(bool enabled);
void zoya_charge_stop_set_threshold(int threshold);
bool zoya_charge_stop_is_enabled(void);
bool zoya_charge_stop_is_supported(void);
bool zoya_charge_stop_clamp_prop(struct power_supply *psy,
				 enum power_supply_property psp,
				 union power_supply_propval *val);

#endif /* _ZOYA_CHARGE_STOP_H */
