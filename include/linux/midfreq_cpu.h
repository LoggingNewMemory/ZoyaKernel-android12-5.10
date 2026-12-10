/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * include/linux/midfreq_cpu.h
 * MidFreq CPU — PM QoS middle-frequency API (built on FREQ_QOS_MIN / FREQ_QOS_MAX)
 * Author: Kana Wesley Yamada
 */

#ifndef _MIDFREQ_CPU_H
#define _MIDFREQ_CPU_H

#include <linux/cpufreq.h>
#include <linux/pm_qos.h>

/**
 * struct midfreq_cpu_request - Paired MIN/MAX PM QoS request for locking a CPU policy to mid freq
 * @min_req: FREQ_QOS_MIN request
 * @max_req: FREQ_QOS_MAX request
 * @active:  True once both requests are registered with policy->constraints
 */
struct midfreq_cpu_request {
	struct freq_qos_request min_req;
	struct freq_qos_request max_req;
	bool active;
};

/**
 * midfreq_cpu_get_freq - Return the valid middle OPP frequency (kHz) for @policy
 * @policy: Target cpufreq policy
 *
 * Selects the valid entry in @policy->freq_table closest to the midpoint
 * between @policy->cpuinfo.min_freq and @policy->cpuinfo.max_freq (or the
 * raw midpoint if @policy->freq_table is NULL). Returns 0 if @policy is NULL.
 */
unsigned int midfreq_cpu_get_freq(struct cpufreq_policy *policy);

/**
 * midfreq_cpu_add_request - Add a FREQ_QOS_MIN or FREQ_QOS_MAX request set to mid freq
 * @policy: Target cpufreq policy
 * @req:    Caller-owned freq_qos_request
 * @type:   FREQ_QOS_MIN (floor at mid) or FREQ_QOS_MAX (ceiling at mid)
 */
int midfreq_cpu_add_request(struct cpufreq_policy *policy,
			    struct freq_qos_request *req,
			    enum freq_qos_req_type type);

/**
 * midfreq_cpu_update_request - Update an active FREQ_QOS_MIN/MAX request to mid freq
 * @policy: Target cpufreq policy
 * @req:    Active freq_qos_request
 */
int midfreq_cpu_update_request(struct cpufreq_policy *policy,
			       struct freq_qos_request *req);

/**
 * midfreq_cpu_lock_add - Register a paired MIN/MAX request initialized to unlocked defaults
 * @policy: Target cpufreq policy
 * @req:    Caller-owned midfreq_cpu_request
 */
int midfreq_cpu_lock_add(struct cpufreq_policy *policy,
			 struct midfreq_cpu_request *req);

/**
 * midfreq_cpu_lock_enable - Clamp both MIN and MAX QoS requests to mid freq
 * @policy: Target cpufreq policy
 * @req:    Active midfreq_cpu_request
 */
int midfreq_cpu_lock_enable(struct cpufreq_policy *policy,
			    struct midfreq_cpu_request *req);

/**
 * midfreq_cpu_lock_disable - Release mid-freq clamp back to default MIN/MAX range
 * @policy: Target cpufreq policy
 * @req:    Active midfreq_cpu_request
 */
int midfreq_cpu_lock_disable(struct cpufreq_policy *policy,
			     struct midfreq_cpu_request *req);

/**
 * midfreq_cpu_lock_remove - Unregister both MIN and MAX QoS requests
 * @req: Active midfreq_cpu_request
 */
int midfreq_cpu_lock_remove(struct midfreq_cpu_request *req);

#endif /* _MIDFREQ_CPU_H */
