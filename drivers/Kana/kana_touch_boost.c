// SPDX-License-Identifier: GPL-3.0-only
// Kana Touch Boost — Schedutil Hook Edition
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/workqueue.h>
#include <linux/input.h>
#include <linux/zoyakernel.h>
#include "IOCTL_Library.h"

/* Hook from drivers/input/input.c */
extern void (*kana_boost_hook)(void);

/* Direct schedutil boost flag from kernel/sched/cpufreq_schedutil.c */
extern bool yamada_is_boosted;

#define BOOST_DURATION_BALANCED_MS 100
#define BOOST_DURATION_GAMING_MS   300

bool kana_touch_boost_enabled = true;
int kana_touch_boost_duration = BOOST_DURATION_BALANCED_MS;

static struct delayed_work boost_off_work;
static struct delayed_work touch_boost_init_work;

static void yamada_boost_off_work(struct work_struct *work)
{
	WRITE_ONCE(yamada_is_boosted, false);
}

void kana_touch_boost_off(void)
{
	cancel_delayed_work_sync(&boost_off_work);
	WRITE_ONCE(yamada_is_boosted, false);
}
EXPORT_SYMBOL(kana_touch_boost_off);

static void kana_touch_boost_trigger(void)
{
	WRITE_ONCE(yamada_is_boosted, true);
	mod_delayed_work(system_wq, &boost_off_work, msecs_to_jiffies(kana_touch_boost_duration));
}

void kana_touch_boost_set_mode(int mode)
{
	if (mode == 0) {
		kana_touch_boost_enabled = false;
		WRITE_ONCE(kana_boost_hook, NULL);
		kana_touch_boost_off();
		pr_info("kana_touch_boost: disabled\n");
	} else if (mode == 2) {
		kana_touch_boost_enabled = true;
		kana_touch_boost_duration = BOOST_DURATION_GAMING_MS;
		WRITE_ONCE(kana_boost_hook, kana_touch_boost_trigger);
		pr_info("kana_touch_boost: gaming mode (300ms)\n");
	} else {
		kana_touch_boost_enabled = true;
		kana_touch_boost_duration = BOOST_DURATION_BALANCED_MS;
		WRITE_ONCE(kana_boost_hook, kana_touch_boost_trigger);
		pr_info("kana_touch_boost: balanced mode (100ms)\n");
	}
}
EXPORT_SYMBOL(kana_touch_boost_set_mode);

static void touch_boost_init_worker(struct work_struct *work)
{
	int mode;

	// Mandatory: /data must be checked
	mode = zoya_get_touch_boost_mode();
	kana_touch_boost_set_mode(mode);
}

static int __init kana_touch_boost_init(void)
{
	INIT_DELAYED_WORK(&boost_off_work, yamada_boost_off_work);
	INIT_DELAYED_WORK(&touch_boost_init_work, touch_boost_init_worker);

	// Default to balanced mode until /data config is evaluated
	kana_touch_boost_set_mode(1);

	schedule_delayed_work(&touch_boost_init_work, msecs_to_jiffies(15000));
	pr_info("kana_touch_boost: initialized (awaiting /data config)\n");
	return 0;
}

static void __exit kana_touch_boost_exit(void)
{
	WRITE_ONCE(kana_boost_hook, NULL);
	cancel_delayed_work_sync(&touch_boost_init_work);
	kana_touch_boost_off();
	pr_info("kana_touch_boost: unloaded\n");
}

module_init(kana_touch_boost_init);
module_exit(kana_touch_boost_exit);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Kana Touch Boost — Schedutil Direct Hook Edition");