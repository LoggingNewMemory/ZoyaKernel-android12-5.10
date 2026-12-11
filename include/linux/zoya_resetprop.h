#ifndef _ZOYA_RESETPROP_H
#define _ZOYA_RESETPROP_H

/**
 * zoya_resetprop - Force-set or overwrite an Android property directly from kernel
 * @prop: The property name (e.g. "ro.boot.verifiedbootstate")
 * @val:  The property value (e.g. "green", max 91 bytes)
 *
 * Overwrites existing properties (including ro.*) in-place inside
 * /dev/__properties__/ via the AOSP prop_area trie, and also queues an
 * init.rc setprop so brand-new properties get created with proper SELinux
 * context on boot.
 *
 * Returns 0 on success, or negative error code.
 */
int zoya_resetprop(const char *prop, const char *val);

#endif /* _ZOYA_RESETPROP_H */
