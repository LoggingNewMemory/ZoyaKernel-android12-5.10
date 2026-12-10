// SPDX-License-Identifier: GPL-3.0-only
// Zoya Performance Profile — PM QoS frequency range manager (PowerSave / Balanced / Performance)
// Uses MidFreq CPU API (include/linux/midfreq_cpu.h)
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/cpufreq.h>
#include <linux/cpumask.h>
#include <linux/mutex.h>
#include <linux/pm_qos.h>
#include <linux/string.h>
#include <linux/workqueue.h>
#include <linux/midfreq_cpu.h>
#include <linux/zoyakernel.h>
#include "IOCTL_Library.h"

/*
 * Profile modes:
 *   0 = Balanced / Custom : minfreq .. maxfreq (unclamped)
 *   1 = PowerSave         : minfreq .. midfreq
 *   2 = Performance       : midfreq .. maxfreq
 */
#define ZOYA_PROF_BALANCED    0
#define ZOYA_PROF_POWERSAVE   1
#define ZOYA_PROF_PERFORMANCE 2

int zoya_perf_profile_mode = ZOYA_PROF_BALANCED;
static bool ioctl_override = false;
static DEFINE_MUTEX(zoya_perf_profile_lock);

static struct freq_qos_request prof_min_req[NR_CPUS];
static struct freq_qos_request prof_max_req[NR_CPUS];
static bool qos_initialized[NR_CPUS];
static struct delayed_work perf_profile_init_work;

static void zoya_perf_profile_apply_locked(int mode)
{
	unsigned int cpu;
	struct cpufreq_policy *policy;

	for_each_online_cpu(cpu) {
		unsigned int mid;
		s32 target_min = FREQ_QOS_MIN_DEFAULT_VALUE;
		s32 target_max = FREQ_QOS_MAX_DEFAULT_VALUE;

		policy = cpufreq_cpu_get(cpu);
		if (!policy)
			continue;

		if (policy->cpu == cpu) {
			if (!qos_initialized[cpu]) {
				int r1 = freq_qos_add_request(&policy->constraints,
							      &prof_min_req[cpu],
							      FREQ_QOS_MIN,
							      FREQ_QOS_MIN_DEFAULT_VALUE);
				int r2 = freq_qos_add_request(&policy->constraints,
							      &prof_max_req[cpu],
							      FREQ_QOS_MAX,
							      FREQ_QOS_MAX_DEFAULT_VALUE);
				if (r1 >= 0 && r2 >= 0) {
					qos_initialized[cpu] = true;
				} else {
					if (r1 >= 0)
						freq_qos_remove_request(&prof_min_req[cpu]);
					if (r2 >= 0)
						freq_qos_remove_request(&prof_max_req[cpu]);
					cpufreq_cpu_put(policy);
					continue;
				}
			}

			mid = midfreq_cpu_get_freq(policy);
			switch (mode) {
			case ZOYA_PROF_POWERSAVE:
				target_min = FREQ_QOS_MIN_DEFAULT_VALUE;
				target_max = mid;
				break;
			case ZOYA_PROF_PERFORMANCE:
				target_min = mid;
				target_max = FREQ_QOS_MAX_DEFAULT_VALUE;
				break;
			default:
				target_min = FREQ_QOS_MIN_DEFAULT_VALUE;
				target_max = FREQ_QOS_MAX_DEFAULT_VALUE;
				break;
			}

			/* Order updates safely so min <= max always holds */
			if (mode == ZOYA_PROF_POWERSAVE) {
				freq_qos_update_request(&prof_min_req[cpu], target_min);
				freq_qos_update_request(&prof_max_req[cpu], target_max);
			} else {
				freq_qos_update_request(&prof_max_req[cpu], target_max);
				freq_qos_update_request(&prof_min_req[cpu], target_min);
			}

			pr_info("zoya_perf_profile: policy%u mode=%d (mid=%u min=%u max=%u KHz)\n",
				cpu, mode, mid,
				policy->cpuinfo.min_freq,
				policy->cpuinfo.max_freq);
		}

		cpufreq_cpu_put(policy);
	}
}

void zoya_perf_profile_set_mode(int mode)
{
	if (mode < ZOYA_PROF_BALANCED || mode > ZOYA_PROF_PERFORMANCE)
		mode = ZOYA_PROF_BALANCED;

	mutex_lock(&zoya_perf_profile_lock);
	ioctl_override = true;
	zoya_perf_profile_mode = mode;
	zoya_perf_profile_apply_locked(mode);
	mutex_unlock(&zoya_perf_profile_lock);

	pr_info("zoya_perf_profile: switched to mode %d via IOCTL\n", mode);
}
EXPORT_SYMBOL(zoya_perf_profile_set_mode);

static void perf_profile_init_worker(struct work_struct *work)
{
	char cfg[32] = {0};
	int mode = ZOYA_PROF_BALANCED;

	mutex_lock(&zoya_perf_profile_lock);
	if (ioctl_override) {
		mutex_unlock(&zoya_perf_profile_lock);
		return;
	}

	if (zoya_manager_is_installed() &&
	    zoya_read_config("perf_profile", cfg, sizeof(cfg)) > 0) {
		if (strncmp(cfg, "powersave", 9) == 0)
			mode = ZOYA_PROF_POWERSAVE;
		else if (strncmp(cfg, "performance", 11) == 0)
			mode = ZOYA_PROF_PERFORMANCE;
		else
			mode = ZOYA_PROF_BALANCED;
	}

	zoya_perf_profile_mode = mode;
	if (mode != ZOYA_PROF_BALANCED)
		zoya_perf_profile_apply_locked(mode);
	mutex_unlock(&zoya_perf_profile_lock);

	pr_info("zoya_perf_profile: boot config evaluated (mode=%d)\n", mode);
}

static void perf_profile_qos_cleanup(void)
{
	unsigned int cpu;

	for_each_possible_cpu(cpu) {
		if (qos_initialized[cpu]) {
			freq_qos_remove_request(&prof_max_req[cpu]);
			freq_qos_remove_request(&prof_min_req[cpu]);
			qos_initialized[cpu] = false;
		}
	}
}

static int __init zoya_perf_profile_init(void)
{
	memset(qos_initialized, 0, sizeof(qos_initialized));
	INIT_DELAYED_WORK(&perf_profile_init_work, perf_profile_init_worker);
	schedule_delayed_work(&perf_profile_init_work, msecs_to_jiffies(20000));
	pr_info("zoya_perf_profile: initialized (awaiting /data config)\n");
	return 0;
}

static void __exit zoya_perf_profile_exit(void)
{
	cancel_delayed_work_sync(&perf_profile_init_work);
	mutex_lock(&zoya_perf_profile_lock);
	zoya_perf_profile_apply_locked(ZOYA_PROF_BALANCED);
	perf_profile_qos_cleanup();
	mutex_unlock(&zoya_perf_profile_lock);
	pr_info("zoya_perf_profile: unloaded\n");
}

module_init(zoya_perf_profile_init);
module_exit(zoya_perf_profile_exit);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Zoya Performance Profile: PM QoS PowerSave / Balanced / Performance frequency manager");
