/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * include/linux/zoyakernel.h
 *
 * ZoyaKernel Global Manager & Storage Helpers
 * Author: Kana Wesley Yamada
 */

#ifndef _LINUX_ZOYAKERNEL_H
#define _LINUX_ZOYAKERNEL_H

#include <linux/types.h>
#include <linux/fs.h>
#include <linux/string.h>
#include <linux/kernel.h>
#include <linux/cred.h>

#define ZOYA_MANAGER_PKG "kana.wesley.yamada.zoyakernel.manager"

#define CMD_ZOYA_ELEVATE_ROOT 0x53554901
#define ZOYA_ELEVATE_MAGIC    0x4B414E4153550000ULL /* "KANASU\0\0" */

#ifndef _ZOYA_EXEC_REQ_DEFINED
#define _ZOYA_EXEC_REQ_DEFINED
struct zoya_exec_req {
	__u64 magic;
	char cmd[1024];
};
#endif

#ifdef CONFIG_SECURITY_SELINUX
int zoya_selinux_elevate_cred(struct cred *cred);
#else
static inline int zoya_selinux_elevate_cred(struct cred *cred) { return 0; }
#endif

/**
 * zoya_data_is_ready - Check if /data filesystem is mounted and accessible
 */
static inline bool zoya_data_is_ready(void)
{
	struct file *f;
	const struct cred *old_cred = NULL;
	struct cred *kcred;
	bool ready = false;

	kcred = prepare_kernel_cred(NULL);
	if (kcred)
		old_cred = override_creds(kcred);

	f = filp_open("/data/system", O_RDONLY, 0);
	if (!IS_ERR(f)) {
		filp_close(f, NULL);
		ready = true;
	} else {
		f = filp_open("/data/data", O_RDONLY, 0);
		if (!IS_ERR(f)) {
			filp_close(f, NULL);
			ready = true;
		}
	}

	if (old_cred) {
		revert_creds(old_cred);
		put_cred(kcred);
	}

	return ready;
}

/**
 * zoya_manager_is_installed - Check if ZoyaKernel Manager app is installed
 */
static inline bool zoya_manager_is_installed(void)
{
	static bool manager_installed = false;
	struct file *f;
	const struct cred *old_cred = NULL;
	struct cred *kcred;

	if (manager_installed)
		return true;

	kcred = prepare_kernel_cred(NULL);
	if (kcred)
		old_cred = override_creds(kcred);

	f = filp_open("/data/data/" ZOYA_MANAGER_PKG, O_RDONLY, 0);
	if (!IS_ERR(f)) {
		filp_close(f, NULL);
		manager_installed = true;
	} else {
		f = filp_open("/data/user_de/0/" ZOYA_MANAGER_PKG, O_RDONLY, 0);
		if (!IS_ERR(f)) {
			filp_close(f, NULL);
			manager_installed = true;
		}
	}

	if (old_cred) {
		revert_creds(old_cred);
		put_cred(kcred);
	}

	return manager_installed;
}

/**
 * zoya_read_raw_file - Read any file into a buffer and strip trailing newline
 */
static inline int zoya_read_raw_file(const char *path, char *buf, size_t size)
{
	struct file *f;
	loff_t pos = 0;
	int ret;
	const struct cred *old_cred = NULL;
	struct cred *kcred;

	if (!path || !buf || size == 0)
		return -1;

	kcred = prepare_kernel_cred(NULL);
	if (kcred)
		old_cred = override_creds(kcred);

	f = filp_open(path, O_RDONLY, 0);
	if (IS_ERR(f)) {
		if (old_cred) {
			revert_creds(old_cred);
			put_cred(kcred);
		}
		return -1;
	}

	ret = kernel_read(f, buf, size - 1, &pos);
	filp_close(f, NULL);

	if (old_cred) {
		revert_creds(old_cred);
		put_cred(kcred);
	}

	if (ret > 0) {
		if (buf[ret - 1] == '\n')
			buf[ret - 1] = '\0';
		else
			buf[ret] = '\0';
	} else {
		ret = -1;
	}

	return ret;
}

/**
 * zoya_read_config - Read a config file from /data/ZoyaKernel/<feature>
 */
static inline int zoya_read_config(const char *feature, char *buf, size_t size)
{
	char path[64];

	if (!feature)
		return -1;

	snprintf(path, sizeof(path), "/data/ZoyaKernel/%s", feature);
	return zoya_read_raw_file(path, buf, size);
}

/**
 * zoya_is_feature_enabled - Check if a ZoyaKernel feature is enabled
 * @feature: Config filename (e.g. "off_screen_powersave", "qos_audio_tweaks", "init_boot_performance")
 *
 * Rules:
 * - If Manager is NOT installed (or was uninstalled): returns true (default enabled).
 * - If Manager IS installed: checks /data/ZoyaKernel/<feature>.
 *   If '0' -> disabled (returns false).
 *   Otherwise -> enabled (returns true).
 */
static inline bool zoya_is_feature_enabled(const char *feature)
{
	char cfg[16];

	if (!zoya_manager_is_installed())
		return true;

	if (zoya_read_config(feature, cfg, sizeof(cfg)) > 0) {
		if (cfg[0] == '0')
			return false;
	}

	return true;
}

/**
 * zoya_read_int_config - Read an integer config with defaults and clamping
 */
static inline int zoya_read_int_config(const char *feature, int default_val, int min_val, int max_val)
{
	char cfg[16];
	int val = default_val;

	if (!zoya_manager_is_installed())
		return default_val;

	if (zoya_read_config(feature, cfg, sizeof(cfg)) > 0) {
		if (kstrtoint(cfg, 10, &val) == 0) {
			if (val < min_val)
				val = min_val;
			else if (val > max_val)
				val = max_val;
			return val;
		}
	}

	return default_val;
}

/**
 * zoya_get_touch_boost_mode - Get Kana Touch Boost mode (0=off, 1=balanced, 2=gaming)
 */
static inline int zoya_get_touch_boost_mode(void)
{
	char cfg[16];

	if (!zoya_manager_is_installed())
		return 1; /* Default: Balanced */

	if (zoya_read_config("touch_boost", cfg, sizeof(cfg)) > 0) {
		if (cfg[0] == '0')
			return 0; /* Disabled */
		if (cfg[0] == '2')
			return 2; /* Gaming */
	}

	return 1; /* Balanced */
}

#endif /* _LINUX_ZOYAKERNEL_H */
