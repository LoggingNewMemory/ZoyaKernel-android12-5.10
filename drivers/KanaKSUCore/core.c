// SPDX-License-Identifier: GPL-3.0-only
/*
 * KanaKSUCore - Minimal KernelSU Core for ZoyaKernel (Vanilla)
 *
 * Referenced and adapted from KernelSU & KernelSU Next:
 *   - KernelSU: Copyright (C) 2023 weishu <tiann@tiann.net>
 *     https://github.com/tiann/KernelSU
 *   - KernelSU Next: Copyright (C) 2024-2026 KernelSU Next Team / rifsxd
 *     https://github.com/KernelSU-Next/KernelSU-Next
 *
 * Adapted and integrated for ZoyaKernel by Kana Wesley Yamada
 */

#include <linux/module.h>
#include <linux/kprobes.h>
#include <linux/security.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/cred.h>
#include <linux/dcache.h>
#include <linux/fdtable.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/rcupdate.h>
#include <linux/stat.h>
#include <linux/uaccess.h>
#include <linux/uio.h>
#include <linux/workqueue.h>

#include "arch.h"

extern void yamada_ksu_init_selinux_hooks(void);
extern void yamada_ksu_exit_selinux_hooks(void);
extern void ksu_throne_tracker_init(void);
extern void ksu_throne_tracker_exit(void);

struct cred *ksu_cred = NULL;
EXPORT_SYMBOL(ksu_cred);

char zoya_rc_buf[4096] = {0};
size_t zoya_rc_len = 0;
static ssize_t zoya_rc_pos = 0;

void ksu_zoya_add_prop(const char *prop, const char *val)
{
	char buf[256];

	snprintf(buf, sizeof(buf), "\non property:sys.boot_completed=1\n    setprop %s \"%s\"\n", prop, val);
	strlcat(zoya_rc_buf, buf, sizeof(zoya_rc_buf));
	zoya_rc_len = strlen(zoya_rc_buf);
}
EXPORT_SYMBOL(ksu_zoya_add_prop);

static ssize_t (*orig_read)(struct file *, char __user *, size_t, loff_t *);
static ssize_t (*orig_read_iter)(struct kiocb *, struct iov_iter *);
static struct file_operations fops_proxy;
static bool rc_hooked = false;
static bool vfs_read_kp_registered = false;
static bool vfs_fstat_krp_registered = false;
static struct work_struct stop_rc_hooks_work;

static ssize_t read_proxy(struct file *file, char __user *buf, size_t count, loff_t *pos)
{
	ssize_t ret = 0;
	size_t append_count;

	if (zoya_rc_pos > 0 && zoya_rc_pos < (ssize_t)zoya_rc_len)
		goto append_zoya_rc;

	ret = orig_read(file, buf, count, pos);
	if (ret != 0)
		return ret;

	if (zoya_rc_pos >= (ssize_t)zoya_rc_len)
		return ret;

	pr_info("KanaKSUCore: read_proxy orig read finished, appending zoya rc (%zu bytes)\n", zoya_rc_len);

append_zoya_rc:
	if (zoya_rc_pos < (ssize_t)zoya_rc_len && (size_t)ret < count) {
		append_count = zoya_rc_len - zoya_rc_pos;
		if (append_count > count - ret)
			append_count = count - ret;
		if (copy_to_user(buf + ret, zoya_rc_buf + zoya_rc_pos, append_count)) {
			pr_warn("KanaKSUCore: read_proxy zoya append error at %zd\n", zoya_rc_pos);
			return ret;
		}
		zoya_rc_pos += append_count;
		ret += append_count;
		if (zoya_rc_pos == (ssize_t)zoya_rc_len)
			pr_info("KanaKSUCore: read_proxy zoya append done\n");
	}

	return ret;
}

static ssize_t read_iter_proxy(struct kiocb *iocb, struct iov_iter *to)
{
	ssize_t ret = 0;
	size_t append_count;

	if (zoya_rc_pos > 0 && zoya_rc_pos < (ssize_t)zoya_rc_len)
		goto append_zoya_rc;

	ret = orig_read_iter(iocb, to);
	if (ret != 0)
		return ret;

	if (zoya_rc_pos >= (ssize_t)zoya_rc_len)
		return ret;

	pr_info("KanaKSUCore: read_iter_proxy orig read finished, appending zoya rc (%zu bytes)\n", zoya_rc_len);

append_zoya_rc:
	if (zoya_rc_pos < (ssize_t)zoya_rc_len) {
		append_count = copy_to_iter(zoya_rc_buf + zoya_rc_pos, zoya_rc_len - zoya_rc_pos, to);
		if (!append_count) {
			pr_warn("KanaKSUCore: read_iter_proxy zoya append error at %zd\n", zoya_rc_pos);
			return ret;
		}
		zoya_rc_pos += append_count;
		ret += append_count;
		if (zoya_rc_pos == (ssize_t)zoya_rc_len)
			pr_info("KanaKSUCore: read_iter_proxy zoya append done\n");
	}

	return ret;
}

static bool is_init_rc(struct file *fp)
{
	char path[256];
	char *dpath;

	if (!fp || strcmp(current->comm, "init") != 0)
		return false;

	if (!d_is_reg(fp->f_path.dentry))
		return false;

	dpath = d_path(&fp->f_path, path, sizeof(path));
	if (IS_ERR(dpath))
		return false;

	return strcmp(dpath, "/system/etc/init/hw/init.rc") == 0;
}

struct zoya_fstat_data {
	void __user *statbuf;
};

static int sys_fstat_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct zoya_fstat_data *data = (struct zoya_fstat_data *)ri->data;
	struct pt_regs *real_regs;
	unsigned int fd;
	void __user *statbuf;
	struct file *file;
	bool is_rc;

	if (zoya_rc_len == 0 || strcmp(current->comm, "init") != 0)
		return 1;

	real_regs = PT_REAL_REGS(regs);
	fd = (unsigned int)PT_REGS_PARM1(real_regs);
	statbuf = (void __user *)PT_REGS_PARM2(real_regs);
	if (!statbuf)
		return 1;

	rcu_read_lock();
	file = fcheck(fd);
	is_rc = file && is_init_rc(file);
	rcu_read_unlock();

	if (!is_rc)
		return 1;

	data->statbuf = statbuf;
	return 0;
}

static int sys_fstat_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct zoya_fstat_data *data = (struct zoya_fstat_data *)ri->data;
	void __user *st_size_ptr;
	long size = 0;
	long new_size;

	if (regs_return_value(regs) != 0 || !data->statbuf || zoya_rc_len == 0)
		return 0;

	st_size_ptr = data->statbuf + offsetof(struct stat, st_size);
	if (!copy_from_user_nofault(&size, st_size_ptr, sizeof(long))) {
		new_size = size + (long)zoya_rc_len;
		if (!copy_to_user_nofault(st_size_ptr, &new_size, sizeof(long))) {
			pr_info("KanaKSUCore: fstat init.rc size %ld -> %ld (+%zu)\n",
				size, new_size, zoya_rc_len);
		} else {
			pr_err("KanaKSUCore: fstat init.rc copy_to_user failed\n");
		}
	} else {
		pr_err("KanaKSUCore: fstat init.rc copy_from_user failed\n");
	}
	return 0;
}

static struct kretprobe vfs_fstat_krp = {
	.kp.symbol_name = SYS_FSTAT_SYMBOL,
	.entry_handler = sys_fstat_entry,
	.handler = sys_fstat_ret,
	.data_size = sizeof(struct zoya_fstat_data),
	.maxactive = 8,
};

static int vfs_read_pre(struct kprobe *p, struct pt_regs *regs)
{
	struct file *file;

	if (rc_hooked || zoya_rc_len == 0 || strcmp(current->comm, "init") != 0)
		return 0;

	file = (struct file *)PT_REGS_PARM1(regs);
	if (!is_init_rc(file))
		return 0;

	rc_hooked = true;
	pr_info("KanaKSUCore: hooking init.rc read (zoya_rc_len=%zu)\n", zoya_rc_len);

	memcpy(&fops_proxy, file->f_op, sizeof(struct file_operations));
	orig_read = file->f_op->read;
	if (orig_read)
		fops_proxy.read = read_proxy;
	orig_read_iter = file->f_op->read_iter;
	if (orig_read_iter)
		fops_proxy.read_iter = read_iter_proxy;
	file->f_op = &fops_proxy;

	schedule_work(&stop_rc_hooks_work);
	return 0;
}

static struct kprobe vfs_read_kp = {
	.symbol_name = "vfs_read",
	.pre_handler = vfs_read_pre,
};

static void do_stop_rc_hooks(struct work_struct *work)
{
	if (vfs_read_kp_registered) {
		unregister_kprobe(&vfs_read_kp);
		vfs_read_kp_registered = false;
	}
	if (vfs_fstat_krp_registered) {
		unregister_kretprobe(&vfs_fstat_krp);
		vfs_fstat_krp_registered = false;
	}
	pr_info("KanaKSUCore: unregistered init.rc hooks\n");
}

static int __init yamada_ksu_core_init(void)
{
	pr_info("KanaKSUCore: Initializing minimal KernelSU features...\n");
	ksu_cred = prepare_creds();
	if (!ksu_cred) {
		ksu_cred = prepare_kernel_cred(NULL);
	}
	yamada_ksu_init_selinux_hooks();
	ksu_throne_tracker_init();

	INIT_WORK(&stop_rc_hooks_work, do_stop_rc_hooks);
	if (register_kprobe(&vfs_read_kp) == 0) {
		vfs_read_kp_registered = true;
		pr_info("KanaKSUCore: vfs_read init.rc hook registered\n");
	} else {
		pr_err("KanaKSUCore: failed to register vfs_read hook\n");
	}

	if (register_kretprobe(&vfs_fstat_krp) == 0) {
		vfs_fstat_krp_registered = true;
		pr_info("KanaKSUCore: vfs_fstat init.rc hook registered\n");
	} else {
		pr_err("KanaKSUCore: failed to register vfs_fstat hook\n");
	}

	return 0;
}

static void __exit yamada_ksu_core_exit(void)
{
	cancel_work_sync(&stop_rc_hooks_work);
	do_stop_rc_hooks(&stop_rc_hooks_work);
	ksu_throne_tracker_exit();
	yamada_ksu_exit_selinux_hooks();
	if (ksu_cred) {
		put_cred(ksu_cred);
		ksu_cred = NULL;
	}
	pr_info("KanaKSUCore: Exited.\n");
}

module_init(yamada_ksu_core_init);
module_exit(yamada_ksu_core_exit);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Kana Minimal KernelSU Core");
