// SPDX-License-Identifier: GPL-3.0-only
// cpuset_tweaks.c
// CPUSet Tweaks — Maximum CPUSet Tweaks (Raco API)
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/kthread.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/cpu.h>
#include <linux/rcupdate.h>
#include <linux/string.h>
#include <linux/raco_override.h>
#include <linux/zoyakernel.h>

#define ENGAGE_DELAY_MS     20000
#define CPUSET_SCAN_MS       5000

bool cpuset_tweaks_enabled = true;

static char all_cores_str[64];
static char no_prime_cores_str[64];
static char little_cores_str[64];
static bool masks_calculated = false;

static int cpuset_tweaks_write_file(const char *path, const char *buf)
{
	struct file *f;
	loff_t pos = 0;
	int ret;

	f = filp_open(path, O_WRONLY, 0);
	if (IS_ERR(f))
		return PTR_ERR(f);

	ret = kernel_write(f, buf, strlen(buf), &pos);
	filp_close(f, NULL);

	return ret < 0 ? ret : 0;
}

static void cpuset_tweaks_calculate_dynamic_masks(void)
{
	int cpu;
	int cap;
	int max_cap = 0, min_cap = 1024;
	struct cpumask all_mask, no_prime_mask, little_mask;
	
	cpumask_clear(&all_mask);
	cpumask_clear(&no_prime_mask);
	cpumask_clear(&little_mask);

	/* 1. Find min and max capacities */
	for_each_possible_cpu(cpu) {
		cap = arch_scale_cpu_capacity(cpu);
		if (cap > max_cap)
			max_cap = cap;
		if (cap < min_cap)
			min_cap = cap;
		cpumask_set_cpu(cpu, &all_mask);
	}

	/* 2. Group CPUs into masks based on capacity */
	for_each_possible_cpu(cpu) {
		cap = arch_scale_cpu_capacity(cpu);
		
		/* If it's a little core, add to little_mask */
		if (cap == min_cap)
			cpumask_set_cpu(cpu, &little_mask);
			
		/* If it's NOT the prime/super core, add to no_prime_mask */
		if (cap < max_cap || max_cap == min_cap)
			cpumask_set_cpu(cpu, &no_prime_mask);
	}

	/* 3. Convert cpumasks to string (e.g. "0-3" or "4-7") using kernel's bitmap list printer */
	snprintf(all_cores_str, sizeof(all_cores_str), "%*pbl\n", cpumask_pr_args(&all_mask));
	snprintf(no_prime_cores_str, sizeof(no_prime_cores_str), "%*pbl\n", cpumask_pr_args(&no_prime_mask));
	snprintf(little_cores_str, sizeof(little_cores_str), "%*pbl\n", cpumask_pr_args(&little_mask));

	pr_info("cpuset_tweaks: Topologies -> All: %*pbl NoPrime: %*pbl Little: %*pbl\n",
		cpumask_pr_args(&all_mask), cpumask_pr_args(&no_prime_mask), cpumask_pr_args(&little_mask));
	masks_calculated = true;
}

// Kana Note:
// Well this thing is actually pretty stupid since I don't know every devices
// cpuset dirs, but I don't have any other way. I added oiface, etc it's because
// I use ColorOS Port ROM (Which probably of course won't exist on other ROMs)

static void cpuset_tweaks_execute_override(void)
{
	// Mandatory: /data must be checked
	if (!zoya_data_is_ready())
		return;

	if (!cpuset_tweaks_enabled)
		return;

	if (!zoya_is_feature_enabled("cpuset_tweaks")) {
		cpuset_tweaks_enabled = false;
		pr_info("cpuset_tweaks: disabled via Manager config\n");
		return;
	}

	if (!masks_calculated)
		cpuset_tweaks_calculate_dynamic_masks();

	/* TIER 1: MAXIMUM PERFORMANCE (Gaming, UI Rendering, Camera) */
	cpuset_tweaks_write_file("/dev/cpuset/top-app/cpus", all_cores_str);
	cpuset_tweaks_write_file("/dev/cpuset/oiface_fg/cpus", all_cores_str);
	cpuset_tweaks_write_file("/dev/cpuset/sf/cpus", all_cores_str);
	cpuset_tweaks_write_file("/dev/cpuset/audio-app/cpus", all_cores_str);
	cpuset_tweaks_write_file("/dev/cpuset/camera-daemon/cpus", all_cores_str);

	/* TIER 2: BALANCED PERFORMANCE (Regular Apps, Saves Battery) */
	cpuset_tweaks_write_file("/dev/cpuset/foreground/cpus", no_prime_cores_str);
	cpuset_tweaks_write_file("/dev/cpuset/foreground_window/cpus", no_prime_cores_str);
	cpuset_tweaks_write_file("/dev/cpuset/display/cpus", no_prime_cores_str);

	/* TIER 3: STRICT BATTERY SAVING (Background Tasks) */
	cpuset_tweaks_write_file("/dev/cpuset/background/cpus", little_cores_str);
	cpuset_tweaks_write_file("/dev/cpuset/system-background/cpus", little_cores_str);
	cpuset_tweaks_write_file("/dev/cpuset/camera-background/cpus", little_cores_str);
	cpuset_tweaks_write_file("/dev/cpuset/restricted/cpus", little_cores_str);
	cpuset_tweaks_write_file("/dev/cpuset/oiface_bg/cpus", little_cores_str);
	cpuset_tweaks_write_file("/dev/cpuset/l-background/cpus", little_cores_str);
	cpuset_tweaks_write_file("/dev/cpuset/h-background/cpus", little_cores_str);
}

static int __init cpuset_tweaks_init(void)
{
	if (!cpuset_tweaks_enabled) {
		pr_info("cpuset_tweaks: disabled via module param\n");
		return 0;
	}

	if (raco_register_rc_override(cpuset_tweaks_execute_override, "cpuset_tweaks.cpuset_lock") == 0)
		pr_info("cpuset_tweaks: CPUSet guard hooked to Raco Global Sniper\n");
	else
		pr_warn("cpuset_tweaks: Raco hook failed, continuing without it\n");

	pr_info("cpuset_tweaks: standing by for /data initialization\n");
	return 0;
}

static void __exit cpuset_tweaks_exit(void)
{
	raco_unregister_rc_override(cpuset_tweaks_execute_override);

	pr_info("cpuset_tweaks: unloaded\n");
}

module_init(cpuset_tweaks_init);
module_exit(cpuset_tweaks_exit);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("CPUSet Tweaks — Maximum CPUSet Tweaks");
