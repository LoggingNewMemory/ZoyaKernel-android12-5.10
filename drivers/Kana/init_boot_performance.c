// init_boot_performance.c
// SPDX-License-Identifier: GPL-3.0-only
// Init-Boot Performance — min=max lock for 30s
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/cpufreq.h>
#include <linux/workqueue.h>
#include <linux/cpu.h>
#include <linux/pm_qos.h>
#include <linux/fs.h>
#include <linux/zoyakernel.h>

#define BOOST_DELAY_MS   10000
#define REVERT_DELAY_MS  30000

bool init_boot_performance_enabled = true;

static struct delayed_work boost_work;
static struct delayed_work revert_work;

/* QoS requests per policy CPU */
static struct freq_qos_request init_boot_performance_min_req[NR_CPUS];
static struct freq_qos_request init_boot_performance_max_req[NR_CPUS];
static bool qos_initialized[NR_CPUS];

static void do_boost(struct work_struct *work)
{
	unsigned int cpu;
	struct cpufreq_policy *policy;

	// Mandatory: /data must be checked
	if (!zoya_data_is_ready())
		return;

	if (!zoya_is_feature_enabled("init_boot_performance"))
		return;

    pr_info("init_boot_performance: jacking in — locking min=max via QoS\n");

    for_each_online_cpu(cpu) {
        policy = cpufreq_cpu_get(cpu);

        if (!policy)
            continue;

        if (policy->cpu == cpu) {
            if (!qos_initialized[cpu]) {
                // Add max_req first (sets ceiling), then min_req (raises floor to meet it). This avoids a transient min > max state in the QoS arbiter.
                freq_qos_add_request(&policy->constraints,
                                     &init_boot_performance_max_req[cpu],
                                     FREQ_QOS_MAX,
                                     policy->cpuinfo.max_freq);
                freq_qos_add_request(&policy->constraints,
                                     &init_boot_performance_min_req[cpu],
                                     FREQ_QOS_MIN,
                                     policy->cpuinfo.max_freq);
                qos_initialized[cpu] = true;
            } else {
                /* Raise ceiling before floor */
                freq_qos_update_request(&init_boot_performance_max_req[cpu],
                                        policy->cpuinfo.max_freq);
                freq_qos_update_request(&init_boot_performance_min_req[cpu],
                                        policy->cpuinfo.max_freq);
            }

            pr_info("init_boot_performance: policy%u locked to %u KHz\n",
                    cpu, policy->cpuinfo.max_freq);
        }

        cpufreq_cpu_put(policy);
    }

    schedule_delayed_work(&revert_work,
                          msecs_to_jiffies(REVERT_DELAY_MS));
}

static void do_revert(struct work_struct *work)
{
    unsigned int cpu;
    struct cpufreq_policy *policy;

    pr_info("init_boot_performance: flatline — restoring original mins via QoS\n");

    for_each_online_cpu(cpu) {
        policy = cpufreq_cpu_get(cpu);

        if (!policy)
            continue;

        if (policy->cpu == cpu && qos_initialized[cpu]) {
            // Lower min_req floor first so it can never exceed the max_req value during the transition, then release the max_req ceiling lock back to hardware max.
            freq_qos_update_request(&init_boot_performance_min_req[cpu],
                                    policy->cpuinfo.min_freq);
            freq_qos_update_request(&init_boot_performance_max_req[cpu],
                                    policy->cpuinfo.max_freq);

            pr_info("init_boot_performance: policy%u restored min=%u max=%u KHz\n",
                    cpu, policy->cpuinfo.min_freq, policy->cpuinfo.max_freq);
        }

        cpufreq_cpu_put(policy);
    }
}

static void init_boot_performance_qos_cleanup(void)
{
    unsigned int cpu;

    for_each_possible_cpu(cpu) {
        if (qos_initialized[cpu]) {
            freq_qos_remove_request(&init_boot_performance_min_req[cpu]);
            freq_qos_remove_request(&init_boot_performance_max_req[cpu]);
            qos_initialized[cpu] = false;
        }
    }
}

static int __init init_boot_performance_init(void)
{
    if (!init_boot_performance_enabled) {
        pr_info("init_boot_performance: disabled\n");
        return 0;
    }

    memset(qos_initialized, 0, sizeof(qos_initialized));

    pr_info("init_boot_performance: standing by — boost in %dms\n",
            BOOST_DELAY_MS);

    INIT_DELAYED_WORK(&boost_work, do_boost);
    INIT_DELAYED_WORK(&revert_work, do_revert);

    schedule_delayed_work(&boost_work,
                          msecs_to_jiffies(BOOST_DELAY_MS));
    return 0;
}

static void __exit init_boot_performance_exit(void)
{
    cancel_delayed_work_sync(&boost_work);
    cancel_delayed_work_sync(&revert_work);
    
    init_boot_performance_qos_cleanup();
    
    pr_info("init_boot_performance: unloaded\n");
}

module_init(init_boot_performance_init);
module_exit(init_boot_performance_exit);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Init-Boot Performance — min=max freq lock during boot, GKI 2.0 safe (PM QoS Method)");
