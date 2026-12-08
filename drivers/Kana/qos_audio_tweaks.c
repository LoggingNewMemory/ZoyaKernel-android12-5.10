// SPDX-License-Identifier: GPL-3.0-only
// qos_audio_tweaks.c
// QoS Audio Tweaks — SCHED_FIFO boost + PM QoS
// Author: Kana Wesley Yamada

#include <linux/kprobes.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/kthread.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/sched.h>
#include <linux/sched/rt.h>
#include <linux/sched/signal.h>
#include <linux/pm_qos.h>
#include <linux/workqueue.h>
#include <linux/cpu.h>
#include <linux/rcupdate.h>
#include <linux/string.h>
#include <linux/atomic.h>
#include <linux/pid.h>
#include <linux/zoyakernel.h>
#include <uapi/linux/sched/types.h>

#define ENGAGE_DELAY_MS     20000
#define AUDIO_SCAN_MS        5000
#define PM_QOS_LATENCY_US     100
#define MAX_AUDIO_PIDS         64

bool qos_audio_tweaks_enabled = true;

static struct pm_qos_request qos_audio_tweaks_pm_qos;
static bool pm_qos_active;

static void qos_audio_tweaks_pm_qos_engage(void)
{
	if (pm_qos_active)
		return;

	cpu_latency_qos_add_request(&qos_audio_tweaks_pm_qos, PM_QOS_LATENCY_US);
	pm_qos_active = true;
}

void qos_audio_tweaks_set_enabled(bool enabled)
{
	qos_audio_tweaks_enabled = enabled;
	if (enabled) {
		qos_audio_tweaks_pm_qos_engage();
	} else if (pm_qos_active) {
		cpu_latency_qos_remove_request(&qos_audio_tweaks_pm_qos);
		pm_qos_active = false;
	}
}
EXPORT_SYMBOL(qos_audio_tweaks_set_enabled);

static struct delayed_work qos_audio_tweaks_init_work;
static bool qos_audio_tweaks_kprobe_registered = false;

// Audio threads
static const char * const audio_threads[] = {
	"audioserver",
	"AudioOut",
	"AudioIn",
	"FastMixer",
	"FastCapture",
	NULL
};

// SCHED_FIFO boost for audio threads
static void qos_audio_tweaks_boost_task(pid_t pid)
{
	struct task_struct *p;
	struct sched_param param = { .sched_priority = 2 };

	rcu_read_lock();
	p = find_task_by_vpid(pid);
	if (p)
		get_task_struct(p);
	rcu_read_unlock();

	if (!p)
		return;

	if (!rt_task(p)) {
		sched_setscheduler_nocheck(p, SCHED_FIFO, &param);
	}

	put_task_struct(p);
}

struct qos_audio_tweaks_boost_work {
	struct work_struct work;
	pid_t pid;
};

static void qos_audio_tweaks_boost_work_func(struct work_struct *work)
{
	struct qos_audio_tweaks_boost_work *bw = container_of(work, struct qos_audio_tweaks_boost_work, work);
	qos_audio_tweaks_boost_task(bw->pid);
	kfree(bw);
}

static void qos_audio_tweaks_queue_boost(pid_t pid)
{
	struct qos_audio_tweaks_boost_work *bw = kmalloc(sizeof(*bw), GFP_ATOMIC);
	if (bw) {
		bw->pid = pid;
		INIT_WORK(&bw->work, qos_audio_tweaks_boost_work_func);
		schedule_work(&bw->work);
	}
}

static int qos_audio_tweaks_set_task_comm_pre(struct kprobe *p, struct pt_regs *regs)
{
	struct task_struct *tsk = (struct task_struct *)regs->regs[0];
	const char *buf = (const char *)regs->regs[1];
	int i;

	if (!qos_audio_tweaks_enabled || !tsk || !buf)
		return 0;

	for (i = 0; audio_threads[i]; i++) {
		if (strncmp(buf, audio_threads[i], TASK_COMM_LEN) == 0) {
			qos_audio_tweaks_queue_boost(tsk->pid);
			break;
		}
	}
	return 0;
}

static struct kprobe qos_audio_tweaks_kprobe = {
	.symbol_name = "__set_task_comm",
	.pre_handler = qos_audio_tweaks_set_task_comm_pre,
};

static void qos_audio_tweaks_init_worker(struct work_struct *work)
{
	int ret;

	if (!qos_audio_tweaks_enabled) {
		pr_info("qos_audio_tweaks: disabled via IOCTL, skipping init\n");
		return;
	}

	// Mandatory: /data must be checked
	if (!zoya_is_feature_enabled("qos_audio_tweaks")) {
		qos_audio_tweaks_set_enabled(false);
		pr_info("qos_audio_tweaks: disabled via Manager config\n");
		return;
	}

	qos_audio_tweaks_pm_qos_engage();

	if (!qos_audio_tweaks_kprobe_registered) {
		ret = register_kprobe(&qos_audio_tweaks_kprobe);
		if (ret < 0) {
			pr_err("qos_audio_tweaks: failed to register kprobe: %d\n", ret);
			return;
		}
		qos_audio_tweaks_kprobe_registered = true;
	}

	pr_info("qos_audio_tweaks: active — kprobes hooked\n");
}

static int __init qos_audio_tweaks_init(void)
{
	INIT_DELAYED_WORK(&qos_audio_tweaks_init_work, qos_audio_tweaks_init_worker);
	schedule_delayed_work(&qos_audio_tweaks_init_work, msecs_to_jiffies(15000));

	pr_info("qos_audio_tweaks: standing by for /data initialization\n");
	return 0;
}

static void __exit qos_audio_tweaks_exit(void)
{
	cancel_delayed_work_sync(&qos_audio_tweaks_init_work);
	if (qos_audio_tweaks_kprobe_registered) {
		unregister_kprobe(&qos_audio_tweaks_kprobe);
		qos_audio_tweaks_kprobe_registered = false;
	}

	if (pm_qos_active) {
		cpu_latency_qos_remove_request(&qos_audio_tweaks_pm_qos);
		pm_qos_active = false;
	}

	pr_info("qos_audio_tweaks: unloaded\n");
}

module_init(qos_audio_tweaks_init);
module_exit(qos_audio_tweaks_exit);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("QoS Audio Tweaks — SCHED_FIFO boost + PM QoS");
