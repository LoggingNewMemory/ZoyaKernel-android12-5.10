#ifndef _IOCTL_LIBRARY_H
#define _IOCTL_LIBRARY_H

#include <linux/types.h>

/* Global variables for ZoyaKernel Manager IOCTL */
extern bool zoya_thermal_enabled;
extern void kana_touch_boost_off(void);
extern void kana_touch_boost_set_mode(int mode);
extern bool kana_touch_boost_enabled;
extern int  kana_touch_boost_duration;
extern bool qos_audio_tweaks_enabled;
extern void qos_audio_tweaks_set_enabled(bool enabled);
extern bool off_screen_powersave_enabled;
extern void off_screen_powersave_set_enabled(bool enabled);
extern int  swappiness_tuner_val;
extern void swappiness_tuner_set(int val);
extern bool cpuset_tweaks_enabled;
extern bool init_boot_performance_enabled;
extern bool zram_tweaks_enabled;
extern void zram_tweaks_set_enabled(bool enabled);
extern char gov_enforcer_target[32];
extern bool gov_enforcer_enabled;
extern void gov_enforcer_set_target(const char *gov);
extern void gov_enforcer_set_enabled(bool enabled);
extern int  zoya_perf_profile_mode;
extern void zoya_perf_profile_set_mode(int mode);
extern bool zoya_charge_stop_enabled;
extern void zoya_charge_stop_set_enabled(bool enabled);
extern void zoya_charge_stop_set_auto(bool enabled);
extern void zoya_charge_stop_set_threshold(int threshold);
extern bool zoya_charge_stop_is_supported(void);

/* Magic IOCTL Commands for /dev/null */
#define CMD_ZOYA_THERMAL 0x392C8989
#define CMD_KANA_TOUCH_BOOST_DISABLE   0x7A1F2C3B
#define CMD_KANA_TOUCH_BOOST_BALANCED  0x5C3E8A1D
#define CMD_QOS_AUDIO_TWEAKS 0x1281817A
#define CMD_OFF_SCREEN_POWERSAVE 0x11EAF5CB
#define CMD_SWAPPINESS_TUNER 0x1B3FB033
#define CMD_CPUSET_TWEAKS 0x2FC6501B
#define CMD_INIT_BOOT_PERFORMANCE 0x27B55B18
#define CMD_ZRAM_TWEAKS 0x3E8B1A4C
#define CMD_GOV_ENFORCER 0x474F5601
#define CMD_ZOYA_PERF_PROFILE 0x50524F46
#define CMD_ZOYA_CHARGE_STOP 0x43484701
#define CMD_ZOYA_CHARGE_AUTO_STOP 0x43484702
#define CMD_ZOYA_CHARGE_STOP_THRESHOLD 0x43484703
#define CMD_ZOYA_CHARGE_STOP_SUPPORTED 0x43484704
#define CMD_ZOYA_MANAGER_VERSION 0x5A564552

#define ZOYA_MANAGER_VERSION "2.0"

#define CMD_ZOYA_ELEVATE_ROOT 0x53554901
#define ZOYA_ELEVATE_MAGIC    0x4B414E4153550000ULL

#endif /* _IOCTL_LIBRARY_H */
