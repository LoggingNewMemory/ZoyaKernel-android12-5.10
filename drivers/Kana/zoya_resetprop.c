// SPDX-License-Identifier: GPL-3.0-only
// drivers/Kana/zoya_resetprop.c
// Zoya In-Kernel Resetprop Engine — Direct /dev/__properties__ prop_area patcher
// Author: Kana Wesley Yamada

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/list.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/workqueue.h>
#include <linux/zoya_resetprop.h>

extern void ksu_zoya_add_prop(const char *prop, const char *val);

/* AOSP Bionic system_properties binary format constants */
#define PROP_AREA_MAGIC          0x504f5250U /* "PROP" */
#define PROP_AREA_DATA_OFFSET    128U
#define PROP_AREA_MAX_SIZE       (128U * 1024U)
#define PROP_VALUE_MAX           92U
#define PROP_LONG_FLAG           (1U << 16)
#define PROP_BT_MAX_STEPS        1024

#define ZOYA_MAX_PROPS           64
#define ZOYA_PROP_NAME_MAX       128

struct zoya_prop_area_hdr {
	u32 bytes_used;
	u32 serial;
	u32 magic;
	u32 version;
	u32 reserved[28];
} __packed;

struct zoya_prop_bt {
	u32 namelen;
	u32 prop;
	u32 left;
	u32 right;
	u32 children;
	char name[];
} __packed;

struct zoya_prop_info {
	u32 serial;
	char value[PROP_VALUE_MAX];
	char name[];
} __packed;

struct zoya_prop_entry {
	char name[ZOYA_PROP_NAME_MAX];
	char val[PROP_VALUE_MAX];
};

static struct zoya_prop_entry zoya_props[ZOYA_MAX_PROPS];
static int zoya_prop_count = 0;
static DEFINE_MUTEX(zoya_prop_lock);

static struct delayed_work resetprop_work;
static int resetprop_pass = 0;
static const unsigned int resetprop_delays_ms[] = { 10000, 15000, 20000 };

/* AOSP cmp_prop_name: compares length first, then lexicographical */
static int cmp_prop_name(const char *one, u32 one_len,
			 const char *two, u32 two_len)
{
	if (one_len < two_len)
		return -1;
	if (one_len > two_len)
		return 1;
	return strncmp(one, two, one_len);
}

static const struct zoya_prop_bt *get_bt(const u8 *data, size_t data_len, u32 off)
{
	const struct zoya_prop_bt *bt;

	if (off >= data_len || data_len - off < sizeof(*bt))
		return NULL;

	bt = (const struct zoya_prop_bt *)(data + off);
	if (bt->namelen > data_len - off - sizeof(*bt))
		return NULL;

	return bt;
}

static const struct zoya_prop_bt *find_prop_bt(const u8 *data, size_t data_len,
					       u32 start_off,
					       const char *name, u32 namelen)
{
	u32 off = start_off;
	int steps = 0;

	while (off != 0 && steps++ < PROP_BT_MAX_STEPS) {
		const struct zoya_prop_bt *bt = get_bt(data, data_len, off);
		int cmp;

		if (!bt)
			return NULL;

		cmp = cmp_prop_name(name, namelen, bt->name, bt->namelen);
		if (cmp == 0)
			return bt;
		else if (cmp < 0)
			off = bt->left;
		else
			off = bt->right;
	}

	return NULL;
}

/* Walk AOSP prop_area trie and return data offset of prop_info (0 if not found) */
static u32 find_prop_info_offset(const u8 *data, size_t data_len, const char *name)
{
	const struct zoya_prop_bt *current_bt = get_bt(data, data_len, 0);
	const char *remaining = name;

	if (!current_bt)
		return 0;

	while (*remaining) {
		const char *sep = strchr(remaining, '.');
		u32 seg_len = sep ? (u32)(sep - remaining) : (u32)strlen(remaining);

		if (seg_len == 0 || current_bt->children == 0)
			return 0;

		current_bt = find_prop_bt(data, data_len, current_bt->children,
					  remaining, seg_len);
		if (!current_bt)
			return 0;

		if (!sep)
			break;
		remaining = sep + 1;
	}

	return current_bt->prop;
}

static bool patch_prop_in_file(struct file *filp, const u8 *buf, size_t buf_len,
			       const char *filename, const char *prop, const char *val)
{
	const u8 *data = buf + PROP_AREA_DATA_OFFSET;
	size_t data_len = buf_len - PROP_AREA_DATA_OFFSET;
	size_t prop_len = strlen(prop);
	size_t val_len = strlen(val);
	u32 pi_data_off;
	size_t pi_file_off;
	const struct zoya_prop_info *pi;
	u32 old_serial, dirty_serial, new_serial, area_serial;
	char val_buf[PROP_VALUE_MAX];
	loff_t pos;

	if (val_len >= PROP_VALUE_MAX)
		return false;

	pi_data_off = find_prop_info_offset(data, data_len, prop);
	if (pi_data_off == 0)
		return false;

	pi_file_off = PROP_AREA_DATA_OFFSET + pi_data_off;
	if (pi_file_off >= buf_len ||
	    buf_len - pi_file_off < sizeof(*pi) + prop_len + 1)
		return false;

	pi = (const struct zoya_prop_info *)(buf + pi_file_off);

	/* Verify exact full property name match */
	if (memcmp(pi->name, prop, prop_len + 1) != 0)
		return false;

	/* Skip Android 10+ long properties (>92 bytes) */
	old_serial = pi->serial;
	if (old_serial & PROP_LONG_FLAG)
		return false;

	/* Already has desired value */
	if (strncmp(pi->value, val, PROP_VALUE_MAX) == 0)
		return false;

	/* 1. Mark prop_info serial dirty (bit 0 = 1) */
	dirty_serial = old_serial | 1U;
	pos = pi_file_off;
	if (kernel_write(filp, &dirty_serial, sizeof(dirty_serial), &pos) != sizeof(dirty_serial))
		return false;

	smp_wmb();

	/* 2. Write zero-padded new value */
	memset(val_buf, 0, sizeof(val_buf));
	memcpy(val_buf, val, val_len);
	pos = pi_file_off + offsetof(struct zoya_prop_info, value);
	if (kernel_write(filp, val_buf, sizeof(val_buf), &pos) != sizeof(val_buf))
		return false;

	smp_wmb();

	/* 3. Publish clean serial with new length and incremented counter */
	new_serial = ((u32)val_len << 24) | (((dirty_serial + 1U) & 0x00ffffffU) & ~PROP_LONG_FLAG);
	pos = pi_file_off;
	if (kernel_write(filp, &new_serial, sizeof(new_serial), &pos) != sizeof(new_serial))
		return false;

	/* 4. Bump prop_area serial so Bionic notices the area update */
	pos = offsetof(struct zoya_prop_area_hdr, serial);
	if (kernel_read(filp, &area_serial, sizeof(area_serial), &pos) == sizeof(area_serial)) {
		area_serial++;
		pos = offsetof(struct zoya_prop_area_hdr, serial);
		kernel_write(filp, &area_serial, sizeof(area_serial), &pos);
	}

	pr_info("zoya_resetprop: patched %s = \"%s\" (in %s)\n", prop, val, filename);
	return true;
}

static int scan_and_patch_area(const char *filename)
{
	char path[256];
	struct file *filp;
	struct zoya_prop_area_hdr hdr;
	loff_t pos = 0;
	size_t read_len;
	u8 *buf;
	ssize_t n;
	int patched = 0;
	int i;

	snprintf(path, sizeof(path), "/dev/__properties__/%s", filename);
	filp = filp_open(path, O_RDWR, 0);
	if (IS_ERR(filp))
		return 0;

	if (kernel_read(filp, &hdr, sizeof(hdr), &pos) != sizeof(hdr))
		goto out_close;

	if (hdr.magic != PROP_AREA_MAGIC ||
	    hdr.bytes_used == 0 ||
	    hdr.bytes_used > PROP_AREA_MAX_SIZE - PROP_AREA_DATA_OFFSET)
		goto out_close;

	read_len = PROP_AREA_DATA_OFFSET + hdr.bytes_used;
	buf = kvmalloc(read_len, GFP_KERNEL);
	if (!buf)
		goto out_close;

	pos = 0;
	n = kernel_read(filp, buf, read_len, &pos);
	if (n == (ssize_t)read_len) {
		mutex_lock(&zoya_prop_lock);
		for (i = 0; i < zoya_prop_count; i++) {
			if (patch_prop_in_file(filp, buf, read_len, filename,
					       zoya_props[i].name, zoya_props[i].val))
				patched++;
		}
		mutex_unlock(&zoya_prop_lock);
	}

	kvfree(buf);

out_close:
	filp_close(filp, NULL);
	return patched;
}

static void bump_global_properties_serial(void)
{
	struct file *filp;
	u32 global_serial = 0;
	loff_t pos = 0;

	filp = filp_open("/dev/__properties__/properties_serial", O_RDWR, 0);
	if (IS_ERR(filp))
		return;

	if (kernel_read(filp, &global_serial, sizeof(global_serial), &pos) == sizeof(global_serial)) {
		global_serial++;
		pos = 0;
		kernel_write(filp, &global_serial, sizeof(global_serial), &pos);
	}

	filp_close(filp, NULL);
}

struct prop_file_node {
	struct list_head list;
	char name[];
};

struct prop_dir_ctx {
	struct dir_context ctx;
	struct list_head head;
	int count;
};

static int prop_dir_filldir(struct dir_context *ctx, const char *name, int namelen,
			    loff_t offset, u64 ino, unsigned int d_type)
{
	struct prop_dir_ctx *pctx = container_of(ctx, struct prop_dir_ctx, ctx);
	struct prop_file_node *node;

	if ((namelen == 1 && name[0] == '.') ||
	    (namelen == 2 && name[0] == '.' && name[1] == '.'))
		return 0;

	if ((namelen == 13 && strncmp(name, "property_info", 13) == 0) ||
	    (namelen == 17 && strncmp(name, "properties_serial", 17) == 0))
		return 0;

	node = kmalloc(sizeof(*node) + namelen + 1, GFP_KERNEL);
	if (!node)
		return 0;

	memcpy(node->name, name, namelen);
	node->name[namelen] = '\0';
	list_add_tail(&node->list, &pctx->head);
	pctx->count++;

	return 0;
}

static void zoya_resetprop_apply_all(void)
{
	struct file *dir;
	struct prop_dir_ctx pctx;
	struct prop_file_node *node, *tmp;
	int total_patched = 0;

	mutex_lock(&zoya_prop_lock);
	if (zoya_prop_count == 0) {
		mutex_unlock(&zoya_prop_lock);
		return;
	}
	mutex_unlock(&zoya_prop_lock);

	INIT_LIST_HEAD(&pctx.head);
	pctx.count = 0;
	pctx.ctx.actor = prop_dir_filldir;
	pctx.ctx.pos = 0;

	dir = filp_open("/dev/__properties__", O_RDONLY | O_DIRECTORY, 0);
	if (IS_ERR(dir)) {
		pr_warn("zoya_resetprop: failed to open /dev/__properties__: %ld\n",
			PTR_ERR(dir));
		return;
	}

	iterate_dir(dir, &pctx.ctx);
	filp_close(dir, NULL);

	list_for_each_entry_safe(node, tmp, &pctx.head, list) {
		total_patched += scan_and_patch_area(node->name);
		list_del(&node->list);
		kfree(node);
	}

	if (total_patched > 0)
		bump_global_properties_serial();

	pr_info("zoya_resetprop: pass %d scanned %d areas, patched %d props\n",
		resetprop_pass, pctx.count, total_patched);
}

static void resetprop_worker(struct work_struct *work)
{
	zoya_resetprop_apply_all();

	if (resetprop_pass < (int)ARRAY_SIZE(resetprop_delays_ms)) {
		schedule_delayed_work(&resetprop_work,
				      msecs_to_jiffies(resetprop_delays_ms[resetprop_pass]));
		resetprop_pass++;
	}
}

int zoya_resetprop(const char *prop, const char *val)
{
	int i;

	if (!prop || !val)
		return -EINVAL;

	if (strlen(prop) >= ZOYA_PROP_NAME_MAX || strlen(val) >= PROP_VALUE_MAX)
		return -EINVAL;

	mutex_lock(&zoya_prop_lock);
	for (i = 0; i < zoya_prop_count; i++) {
		if (strcmp(zoya_props[i].name, prop) == 0) {
			strlcpy(zoya_props[i].val, val, sizeof(zoya_props[i].val));
			break;
		}
	}
	if (i == zoya_prop_count && zoya_prop_count < ZOYA_MAX_PROPS) {
		strlcpy(zoya_props[zoya_prop_count].name, prop, sizeof(zoya_props[0].name));
		strlcpy(zoya_props[zoya_prop_count].val, val, sizeof(zoya_props[0].val));
		zoya_prop_count++;
	}
	mutex_unlock(&zoya_prop_lock);

	/* Also queue in init.rc hook so brand-new props get created with proper SELinux context */
	ksu_zoya_add_prop(prop, val);

	pr_info("zoya_resetprop: queued %s = \"%s\"\n", prop, val);
	return 0;
}
EXPORT_SYMBOL_GPL(zoya_resetprop);

static int __init zoya_resetprop_init(void)
{
	INIT_DELAYED_WORK(&resetprop_work, resetprop_worker);
	schedule_delayed_work(&resetprop_work, msecs_to_jiffies(resetprop_delays_ms[0]));
	resetprop_pass = 1;
	pr_info("zoya_resetprop: In-kernel resetprop engine initialized.\n");
	return 0;
}
late_initcall(zoya_resetprop_init);

MODULE_LICENSE("GPL v3");
MODULE_AUTHOR("Kana Wesley Yamada");
MODULE_DESCRIPTION("Zoya In-Kernel Resetprop Engine");
