#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Host mounts one U-disk. A second MSC device is ignored until the first is removed. */
#define USB_PORT_SLOTS  1

typedef struct {
    bool connected;
    bool mounted;
    uint8_t addr;
    uint8_t hub_port;
    uint16_t vid;
    uint16_t pid;
    uint32_t size_mb;
    char product[40];
    char mount[12];
    char listing[96];
} usb_port_dev_t;

esp_err_t usb_ports_init(void);
void usb_ports_snapshot(usb_port_dev_t out[USB_PORT_SLOTS], int *count);
/* Plug, enumerate, mount, and unplug text for the USB page. */
void usb_ports_bus_text(char *status, size_t status_len, char *detail, size_t detail_len);

#ifdef __cplusplus
}
#endif
