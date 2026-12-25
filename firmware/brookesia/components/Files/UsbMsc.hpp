#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** USB 2.0 HS host + one U-disk, mounted at /usb0. Safe to call once. */
void usb_msc_start(void);

bool usb_msc_mounted(void);
/** True after a USB Video Class camera has enumerated on the host. */
bool usb_uvc_camera_present(void);
/** USB address and UVC stream index of the enumerated camera. Returns false if none. */
bool usb_uvc_camera_info(uint8_t *addr, uint8_t *stream_index);
/** Product name, or empty when no disk is mounted. */
void usb_msc_product(char *dst, size_t len);
/** Empty when no disk is present. Otherwise a short status for the Files page. */
void usb_msc_status(char *dst, size_t len);

#ifdef __cplusplus
}
#endif
