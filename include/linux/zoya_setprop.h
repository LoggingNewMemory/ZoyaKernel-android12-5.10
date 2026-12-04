#ifndef _ZOYA_SETPROP_H
#define _ZOYA_SETPROP_H

/**
 * zoya_setprop - Queue an Android property to be set via usermodehelper
 * @prop: The property name (e.g. "debug.graphics.game_default_frame_rate.disabled")
 * @val: The property value (e.g. "true")
 *
 * Returns 0 on success, or negative error code.
 */
int zoya_setprop(const char *prop, const char *val);

#endif /* _ZOYA_SETPROP_H */
