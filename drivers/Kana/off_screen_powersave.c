// off_screen_powersave.c
// SPDX-License-Identifier: GPL-3.0-only
// Off Screen Powersave — Screen state based CPU frequency throttler
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/cpufreq.h>
#include <linux/mutex.h>
#include <linux/fs.h>
#include <linux/pm_qos.h>
#include <linux/slab.h>
#include <linux/cpumask.h>
#include <linux/zoyakernel.h>

#define DPMS_PATH           "/sys/class/drm/card0-DSI-1/dpms"
#define BACKLIGHT_PATH_1    "/sys/class/leds/lcd-backlight/brightness"
#define BACKLIGHT_PATH_2    "/sys/class/backlight/panel0-backlight/brightness"

#define POLL_INTERVAL_ON_MS  3000 // Slow poll when screen is ON
#define POLL_INTERVAL_OFF_MS 100  // Hair-trigger poll when screen is OFF

bool off_screen_powersave_enabled = true;
static bool is_screen_off = false;
static DEFINE_MUTEX(off_screen_powersave_lock);

/* QoS requests per policy CPU */
static struct freq_qos_request off_screen_powersave_min_req[NR_CPUS];
static struct freq_qos_request off_screen_powersave_max_req[NR_CPUS];
static bool qos_initialized[NR_CPUS];

// QoS init — add requests for all online policy CPUs

static void off_screen_powersave_qos_init(void)
{
    unsigned int cpu;
    struct cpufreq_policy *policy;

    for_each_online_cpu(cpu) {
        policy = cpufreq_cpu_get(cpu);
        if (!policy)
            continue;

        if (policy->cpu == cpu && !qos_initialized[cpu]) {
            freq_qos_add_request(&policy->constraints,
                                 &off_screen_powersave_min_req[cpu],
                                 FREQ_QOS_MIN,
                                 policy->cpuinfo.min_freq);

            freq_qos_add_request(&policy->constraints,
                                 &off_screen_powersave_max_req[cpu],
                                 FREQ_QOS_MAX,
                                 policy->cpuinfo.max_freq);

            qos_initialized[cpu] = true;

            pr_info("off_screen_powersave: QoS initialized for policy%u "
                    "(min=%u max=%u KHz)\n",
                    cpu,
                    policy->cpuinfo.min_freq,
                    policy->cpuinfo.max_freq);
        }

        cpufreq_cpu_put(policy);
    }
}

// CPUFreq — drop to min via QoS

static void off_screen_powersave_set_min_freq(void)
{
    unsigned int cpu;
    struct cpufreq_policy *policy;

    for_each_online_cpu(cpu) {
        policy = cpufreq_cpu_get(cpu);
        if (!policy)
            continue;

        if (policy->cpu == cpu && qos_initialized[cpu]) {
            // Order matters: bring min_req DOWN first so the QoS
            // arbiter never sees min > max during the transition,
            // then clamp max_req down to min_freq.
            freq_qos_update_request(&off_screen_powersave_min_req[cpu],
                                    policy->cpuinfo.min_freq);
            freq_qos_update_request(&off_screen_powersave_max_req[cpu],
                                    policy->cpuinfo.min_freq);
        }
        cpufreq_cpu_put(policy);
    }
}

// CPUFreq — restore via QoS

static void off_screen_powersave_restore_freq(void)
{
    unsigned int cpu;
    struct cpufreq_policy *policy;

    for_each_online_cpu(cpu) {
        policy = cpufreq_cpu_get(cpu);
        if (!policy)
            continue;

        if (policy->cpu == cpu && qos_initialized[cpu]) {
            // Order matters: raise the max_req ceiling first, then
            // restore min_req floor.  Reversing this would momentarily
            // set min > max on the QoS arbiter.
            freq_qos_update_request(&off_screen_powersave_max_req[cpu],
                                    policy->cpuinfo.max_freq);
            freq_qos_update_request(&off_screen_powersave_min_req[cpu],
                                    policy->cpuinfo.min_freq);
        }
        cpufreq_cpu_put(policy);
    }
}

// QoS cleanup

static void off_screen_powersave_qos_cleanup(void)
{
    unsigned int cpu;

    for_each_possible_cpu(cpu) {
        if (qos_initialized[cpu]) {
            freq_qos_remove_request(&off_screen_powersave_min_req[cpu]);
            freq_qos_remove_request(&off_screen_powersave_max_req[cpu]);
            qos_initialized[cpu] = false;
        }
    }
}

// Screen-off / screen-on actions

static void off_screen_powersave_on_screen_off(void)
{
    if (!off_screen_powersave_enabled) return;

    off_screen_powersave_set_min_freq();
    is_screen_off = true;
}

static void off_screen_powersave_on_screen_on(void)
{
    off_screen_powersave_restore_freq();
    is_screen_off = false;
}

void off_screen_powersave_set_enabled(bool enabled)
{
    mutex_lock(&off_screen_powersave_lock);
    off_screen_powersave_enabled = enabled;
    if (!enabled && is_screen_off) {
        off_screen_powersave_on_screen_on();
    }
    mutex_unlock(&off_screen_powersave_lock);
}
EXPORT_SYMBOL(off_screen_powersave_set_enabled);

// Screen State Polling

static struct delayed_work off_screen_powersave_poll_work;

static const char *active_backlight_path = NULL;

static void off_screen_powersave_poll_worker(struct work_struct *work)
{
	char buf[16] = {0};
	bool currently_off = false;

	if (!off_screen_powersave_enabled) {
		schedule_delayed_work(&off_screen_powersave_poll_work, msecs_to_jiffies(POLL_INTERVAL_ON_MS));
		return;
	}

	// 1. Primary check: Backlight brightness. "0" means screen off.
	if (active_backlight_path && zoya_read_raw_file(active_backlight_path, buf, sizeof(buf)) > 0) {
		if (buf[0] == '0' && buf[1] == '\0') {
			currently_off = true;
		}
	}

	// 2. Secondary check: DPMS state. "Off" means screen off.
	if (zoya_read_raw_file(DPMS_PATH, buf, sizeof(buf)) > 0) {
		if (strncmp(buf, "Off", 3) == 0) {
			currently_off = true;
		}
	}

	mutex_lock(&off_screen_powersave_lock);
	if (currently_off && !is_screen_off) {
		off_screen_powersave_on_screen_off();
	} else if (!currently_off && is_screen_off) {
		off_screen_powersave_on_screen_on();
	}
	mutex_unlock(&off_screen_powersave_lock);

	// Asymmetric Polling: If screen is off, check every 100ms for instant wake-up.
	// If screen is on, check every 3000ms because throttling delay on sleep doesn't matter.
	if (currently_off) {
		schedule_delayed_work(&off_screen_powersave_poll_work, msecs_to_jiffies(POLL_INTERVAL_OFF_MS));
	} else {
		schedule_delayed_work(&off_screen_powersave_poll_work, msecs_to_jiffies(POLL_INTERVAL_ON_MS));
	}
}

static struct delayed_work off_screen_powersave_init_work;

static void off_screen_powersave_init_worker(struct work_struct *work)
{
	struct file *f;
	int i;
	const char *backlight_paths[] = {
		BACKLIGHT_PATH_1,
		BACKLIGHT_PATH_2,
		NULL
	};

	if (!off_screen_powersave_enabled) {
		pr_info("off_screen_powersave: disabled via IOCTL, skipping init\n");
		return;
	}

	// Mandatory: /data must be checked
	if (!zoya_is_feature_enabled("off_screen_powersave")) {
		off_screen_powersave_set_enabled(false);
		pr_info("off_screen_powersave: disabled via Manager config\n");
		return;
	}

	pr_info("off_screen_powersave: late init started\n");

	// Hardware detection: Find which backlight path exists
	for (i = 0; backlight_paths[i] != NULL; i++) {
		f = filp_open(backlight_paths[i], O_RDONLY, 0);
		if (!IS_ERR(f)) {
			filp_close(f, NULL);
			active_backlight_path = backlight_paths[i];
			break;
		}
	}

	if (!active_backlight_path) {
		pr_err("off_screen_powersave: No valid BACKLIGHT path found! Aborting module execution.\n");
		return;
	}

	off_screen_powersave_qos_init();
	
	INIT_DELAYED_WORK(&off_screen_powersave_poll_work, off_screen_powersave_poll_worker);
	schedule_delayed_work(&off_screen_powersave_poll_work, msecs_to_jiffies(1000));
	pr_info("off_screen_powersave: VFS polling registered. Screen state hooks active.\n");
}

// Init / Exit

static int __init off_screen_powersave_init(void)
{
    memset(qos_initialized, 0, sizeof(qos_initialized));

    INIT_DELAYED_WORK(&off_screen_powersave_init_work, off_screen_powersave_init_worker);
    schedule_delayed_work(&off_screen_powersave_init_work, msecs_to_jiffies(40000));

    pr_info("off_screen_powersave: standing by for /data initialization\n");
    return 0;
}

static void __exit off_screen_powersave_exit(void)
{
    cancel_delayed_work_sync(&off_screen_powersave_init_work);
    cancel_delayed_work_sync(&off_screen_powersave_poll_work);

    if (is_screen_off) {
        mutex_lock(&off_screen_powersave_lock);
        off_screen_powersave_on_screen_on();
        mutex_unlock(&off_screen_powersave_lock);
    }

    off_screen_powersave_qos_cleanup();

    pr_info("off_screen_powersave: unloaded\n");
}

module_init(off_screen_powersave_init);
module_exit(off_screen_powersave_exit);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Off Screen Powersave: Screen state based CPU frequency throttler");
