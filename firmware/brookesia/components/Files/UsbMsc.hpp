#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** USB 2.0 HS host + one U-disk, mounted at /usb0. Safe to call once. */
void usb_msc_start(void);

bool usb_msc_mounted(void);
/** Product name, or empty when no disk is mounted. */
void usb_msc_product(char *dst, size_t len);
/** Empty when no disk is present. Otherwise a short status for the Files page. */
void usb_msc_status(char *dst, size_t len);

#ifdef __cplusplus
}
#endif
