#ifndef _IOCTL_LIBRARY_H
#define _IOCTL_LIBRARY_H

#include <linux/types.h>

/* Global variables for ZoyaKernel Manager IOCTL */
extern bool zoya_thermal_enabled;
extern void kana_touch_boost_off(void);
extern void kana_touch_boost_set_mode(int mode);
extern bool kana_touch_boost_enabled;
extern int  kana_touch_boost_duration;
extern bool inaho_enabled;
extern void inaho_set_enabled(bool enabled);
extern bool tenebrion_enabled;
extern void tenebrion_set_enabled(bool enabled);
extern int  zoya_swappiness_val;
extern void zoya_set_swappiness(int val);
extern bool zoya_cpuset_enabled;
extern bool zoya_boot_enabled;
extern bool zoya_zram_enabled;
extern void zoya_zram_set_enabled(bool enabled);

/* Magic IOCTL Commands for /dev/null */
#define CMD_ZOYA_THERMAL 0x392C8989
#define CMD_KANA_TOUCH_BOOST_DISABLE  0x7A1F2C3B
#define CMD_KANA_TOUCH_BOOST_BALANCED 0x5C3E8A1D
#define CMD_KANA_TOUCH_BOOST_GAMING   0x3B9C4E2F
#define CMD_INAHO_AUDIO 0x1281817A
#define CMD_TENEBRION 0x11EAF5CB
#define CMD_ZOYA_SWAP 0x1B3FB033
#define CMD_ZOYA_CPUSET 0x2FC6501B
#define CMD_ZOYA_BOOT 0x27B55B18
#define CMD_ZOYA_ZRAM 0x3E8B1A4C

#endif /* _IOCTL_LIBRARY_H */
