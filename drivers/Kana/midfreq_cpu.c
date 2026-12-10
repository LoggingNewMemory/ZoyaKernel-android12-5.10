// SPDX-License-Identifier: GPL-3.0-only
// MidFreq CPU — PM QoS middle-frequency API (built on FREQ_QOS_MIN / FREQ_QOS_MAX)
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/cpufreq.h>
#include <linux/limits.h>
#include <linux/pm_qos.h>
#include <linux/midfreq_cpu.h>

unsigned int midfreq_cpu_get_freq(struct cpufreq_policy *policy)
{
	unsigned int min_f, max_f, ideal, best, best_diff;
	struct cpufreq_frequency_table *pos;

	if (!policy)
		return 0;

	min_f = policy->cpuinfo.min_freq;
	max_f = policy->cpuinfo.max_freq;
	ideal = min_f + (max_f - min_f) / 2;
	best = ideal;
	best_diff = UINT_MAX;

	if (policy->freq_table) {
		cpufreq_for_each_valid_entry(pos, policy->freq_table) {
			unsigned int freq = pos->frequency;
			unsigned int diff;

			if (freq < min_f || freq > max_f)
				continue;

			diff = (freq > ideal) ? (freq - ideal) : (ideal - freq);
			if (diff < best_diff) {
				best_diff = diff;
				best = freq;
			}
		}
	}

	return best;
}
EXPORT_SYMBOL(midfreq_cpu_get_freq);

int midfreq_cpu_add_request(struct cpufreq_policy *policy,
			    struct freq_qos_request *req,
			    enum freq_qos_req_type type)
{
	unsigned int mid;

	if (!policy || !req)
		return -EINVAL;

	if (type != FREQ_QOS_MIN && type != FREQ_QOS_MAX)
		return -EINVAL;

	mid = midfreq_cpu_get_freq(policy);
	return freq_qos_add_request(&policy->constraints, req, type, mid);
}
EXPORT_SYMBOL(midfreq_cpu_add_request);

int midfreq_cpu_update_request(struct cpufreq_policy *policy,
			       struct freq_qos_request *req)
{
	unsigned int mid;

	if (!policy || !req || !freq_qos_request_active(req))
		return -EINVAL;

	mid = midfreq_cpu_get_freq(policy);
	return freq_qos_update_request(req, mid);
}
EXPORT_SYMBOL(midfreq_cpu_update_request);

int midfreq_cpu_lock_add(struct cpufreq_policy *policy,
			 struct midfreq_cpu_request *req)
{
	int ret;

	if (!policy || !req || req->active)
		return -EINVAL;

	ret = freq_qos_add_request(&policy->constraints, &req->min_req,
				   FREQ_QOS_MIN, FREQ_QOS_MIN_DEFAULT_VALUE);
	if (ret < 0)
		return ret;

	ret = freq_qos_add_request(&policy->constraints, &req->max_req,
				   FREQ_QOS_MAX, FREQ_QOS_MAX_DEFAULT_VALUE);
	if (ret < 0) {
		freq_qos_remove_request(&req->min_req);
		return ret;
	}

	req->active = true;
	return 0;
}
EXPORT_SYMBOL(midfreq_cpu_lock_add);

int midfreq_cpu_lock_enable(struct cpufreq_policy *policy,
			    struct midfreq_cpu_request *req)
{
	unsigned int mid;
	int ret;

	if (!policy || !req || !req->active)
		return -EINVAL;

	mid = midfreq_cpu_get_freq(policy);

	/* Lower min first so the QoS arbiter never sees min > max during transition */
	ret = freq_qos_update_request(&req->min_req, FREQ_QOS_MIN_DEFAULT_VALUE);
	if (ret < 0)
		return ret;

	ret = freq_qos_update_request(&req->max_req, mid);
	if (ret < 0)
		return ret;

	return freq_qos_update_request(&req->min_req, mid);
}
EXPORT_SYMBOL(midfreq_cpu_lock_enable);

int midfreq_cpu_lock_disable(struct cpufreq_policy *policy,
			     struct midfreq_cpu_request *req)
{
	int ret;

	if (!policy || !req || !req->active)
		return -EINVAL;

	/* Raise max ceiling first, then lower min floor */
	ret = freq_qos_update_request(&req->max_req, FREQ_QOS_MAX_DEFAULT_VALUE);
	if (ret < 0)
		return ret;

	return freq_qos_update_request(&req->min_req, FREQ_QOS_MIN_DEFAULT_VALUE);
}
EXPORT_SYMBOL(midfreq_cpu_lock_disable);

int midfreq_cpu_lock_remove(struct midfreq_cpu_request *req)
{
	int ret_max = 0, ret_min = 0;

	if (!req || !req->active)
		return -EINVAL;

	if (freq_qos_request_active(&req->max_req))
		ret_max = freq_qos_remove_request(&req->max_req);
	if (freq_qos_request_active(&req->min_req))
		ret_min = freq_qos_remove_request(&req->min_req);

	req->active = false;
	return ret_max < 0 ? ret_max : ret_min;
}
EXPORT_SYMBOL(midfreq_cpu_lock_remove);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("MidFreq CPU: PM QoS middle-frequency API");
