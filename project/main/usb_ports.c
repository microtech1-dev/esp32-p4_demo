/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * USB 2.0 Host on ESP32-P4 HS OTG. The stacked Type-A ports sit behind
 * an onboard hub, but the UI and MSC mount keep only one U-disk at a time.
 * Do not exclusively open every USB device or the hub/MSC drivers cannot claim them.
 */

#include "usb_ports.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <wchar.h>

#include "esp_heap_caps.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "soc/usb_dwc_struct.h"
#include "usb/msc_host.h"
#include "usb/msc_host_vfs.h"
#include "usb/usb_host.h"

static const char *TAG = "usb_ports";

#define USB_HOST_PRIORITY   5
#define MNT_PREFIX          "/usb"

typedef struct {
    uint8_t usb_addr;
    msc_host_device_handle_t msc_device;
    msc_host_vfs_handle_t vfs_handle;
    usb_port_dev_t info;
} msc_slot_t;

typedef struct {
    enum {
        MSG_CONNECTED,
        MSG_DISCONNECTED,
    } id;
    uint8_t addr;
    msc_host_device_handle_t handle;
} msc_msg_t;

static SemaphoreHandle_t s_mux;
static QueueHandle_t s_queue;
static usb_host_client_handle_t s_enum_client;
static msc_slot_t s_slots[USB_PORT_SLOTS];
static usb_port_dev_t s_ports[USB_PORT_SLOTS];
static char s_bus_status[64] = "Status   no USB device";
static char s_bus_detail[160] = "Plug one U-disk into a USB port";
static int s_bus_devices;
static TickType_t s_attach_tick;
static int s_enum_retries;
static bool s_seen_attach;
static bool s_retrying;
static bool s_root_off;
static TickType_t s_root_off_tick;

static void wstr_to_ascii(char *dst, size_t dst_len, const wchar_t *src)
{
    size_t i = 0;
    if (dst_len == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = 0;
        return;
    }
    while (src[i] != 0 && i + 1 < dst_len) {
        wchar_t c = src[i];
        dst[i] = (c >= 32 && c < 127) ? (char)c : '?';
        i++;
    }
    dst[i] = 0;
}

static void copy_text(char *dst, size_t dst_len, const char *src)
{
    if (dst_len == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = 0;
        return;
    }
    size_t n = strnlen(src, dst_len - 1);
    memcpy(dst, src, n);
    dst[n] = 0;
}

static void bus_set_locked(const char *status, const char *detail)
{
    copy_text(s_bus_status, sizeof(s_bus_status), status);
    copy_text(s_bus_detail, sizeof(s_bus_detail), detail);
}

static void ports_rebuild_locked(void)
{
    memset(s_ports, 0, sizeof(s_ports));
    for (int i = 0; i < USB_PORT_SLOTS; i++) {
        if (s_slots[i].msc_device != NULL) {
            s_ports[i] = s_slots[i].info;
        }
    }
}

static int find_free_slot(void)
{
    for (int i = 0; i < USB_PORT_SLOTS; i++) {
        if (s_slots[i].msc_device == NULL) {
            return i;
        }
    }
    return -1;
}

static int find_slot_by_handle(msc_host_device_handle_t handle)
{
    for (int i = 0; i < USB_PORT_SLOTS; i++) {
        if (s_slots[i].msc_device == handle) {
            return i;
        }
    }
    return -1;
}

static const char *fs_from_boot(const uint8_t *sec)
{
    if (memcmp(sec + 3, "EXFAT   ", 8) == 0) {
        return "exFAT";
    }
    if (memcmp(sec + 3, "NTFS    ", 8) == 0) {
        return "NTFS";
    }
    if (memcmp(sec + 82, "FAT32   ", 8) == 0) {
        return "FAT32";
    }
    if (memcmp(sec + 54, "FAT16   ", 8) == 0 || memcmp(sec + 54, "FAT12   ", 8) == 0 ||
        memcmp(sec + 54, "FAT     ", 8) == 0) {
        return "FAT";
    }
    return NULL;
}

static void describe_fs(msc_slot_t *slot)
{
    uint32_t sector_size = 512;
    msc_host_device_info_t info;
    if (msc_host_get_device_info(slot->msc_device, &info) == ESP_OK && info.sector_size >= 512) {
        sector_size = info.sector_size;
    }
    uint8_t *sec = heap_caps_malloc(sector_size, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (sec == NULL) {
        snprintf(slot->info.listing, sizeof(slot->info.listing), "no RAM to read boot sector");
        return;
    }
    const char *fs = NULL;
    if (msc_host_read_sector(slot->msc_device, 0, sec, sector_size) == ESP_OK) {
        fs = fs_from_boot(sec);
        if (fs == NULL && sec[510] == 0x55 && sec[511] == 0xAA) {
            uint32_t lba = (uint32_t)sec[0x1BE + 8] |
                           ((uint32_t)sec[0x1BE + 9] << 8) |
                           ((uint32_t)sec[0x1BE + 10] << 16) |
                           ((uint32_t)sec[0x1BE + 11] << 24);
            if (lba != 0 && msc_host_read_sector(slot->msc_device, lba, sec, sector_size) == ESP_OK) {
                fs = fs_from_boot(sec);
            }
            if (fs == NULL) {
                fs = "MBR";
            }
        }
    }
    heap_caps_free(sec);
    if (fs == NULL) {
        fs = "unknown";
    }
    snprintf(slot->info.listing, sizeof(slot->info.listing), "filesystem %s", fs);
    ESP_LOGW(TAG, "U-disk %s not mounted, %s", slot->info.product, slot->info.listing);
}

static void fill_listing(msc_slot_t *slot)
{
    slot->info.listing[0] = 0;
    DIR *dir = opendir(slot->info.mount);
    if (dir == NULL) {
        snprintf(slot->info.listing, sizeof(slot->info.listing), "(cannot list)");
        return;
    }
    size_t used = 0;
    int n = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && n < 6) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        int wr = snprintf(slot->info.listing + used, sizeof(slot->info.listing) - used,
                          "%s%s", used ? "  " : "", ent->d_name);
        if (wr < 0 || (size_t)wr >= sizeof(slot->info.listing) - used) {
            break;
        }
        used += (size_t)wr;
        n++;
    }
    closedir(dir);
    if (slot->info.listing[0] == 0) {
        snprintf(slot->info.listing, sizeof(slot->info.listing), "(empty)");
    }
}

static esp_err_t mount_msc(uint8_t addr)
{
    int slot = find_free_slot();
    if (slot < 0) {
        ESP_LOGW(TAG, "U-disk already mounted; ignore usb_addr=%u", addr);
        return ESP_ERR_NOT_FOUND;
    }

    memset(&s_slots[slot], 0, sizeof(s_slots[slot]));
    esp_err_t err = msc_host_install_device(addr, &s_slots[slot].msc_device);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "msc_host_install_device addr=%u: %s", addr, esp_err_to_name(err));
        xSemaphoreTake(s_mux, portMAX_DELAY);
        bus_set_locked("Status   U-disk driver failed", esp_err_to_name(err));
        xSemaphoreGive(s_mux);
        return err;
    }
    s_slots[slot].usb_addr = addr;

    const esp_vfs_fat_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 8192,
    };
    snprintf(s_slots[slot].info.mount, sizeof(s_slots[slot].info.mount),
             MNT_PREFIX "%d", slot);
    err = msc_host_vfs_register(s_slots[slot].msc_device, s_slots[slot].info.mount,
                                &mount_config, &s_slots[slot].vfs_handle);
    bool mounted = (err == ESP_OK);
    if (!mounted) {
        ESP_LOGW(TAG, "mount %s failed: %s", s_slots[slot].info.mount, esp_err_to_name(err));
        s_slots[slot].vfs_handle = NULL;
    }

    msc_host_device_info_t info;
    if (msc_host_get_device_info(s_slots[slot].msc_device, &info) == ESP_OK) {
        s_slots[slot].info.vid = info.idVendor;
        s_slots[slot].info.pid = info.idProduct;
        uint64_t bytes = (uint64_t)info.sector_size * (uint64_t)info.sector_count;
        s_slots[slot].info.size_mb = (uint32_t)(bytes / (1024ULL * 1024ULL));
        wstr_to_ascii(s_slots[slot].info.product, sizeof(s_slots[slot].info.product),
                      info.iProduct);
    }
    if (s_slots[slot].info.product[0] == 0) {
        snprintf(s_slots[slot].info.product, sizeof(s_slots[slot].info.product),
                 "U-disk VID %04X", s_slots[slot].info.vid);
    }
    s_slots[slot].info.connected = true;
    s_slots[slot].info.mounted = mounted;
    s_slots[slot].info.addr = addr;
    s_slots[slot].info.hub_port = (uint8_t)(slot + 1);
    if (mounted) {
        fill_listing(&s_slots[slot]);
    } else {
        describe_fs(&s_slots[slot]);
    }

    xSemaphoreTake(s_mux, portMAX_DELAY);
    ports_rebuild_locked();
    if (mounted) {
        bus_set_locked("Status   U-disk mounted", s_slots[slot].info.product);
    } else {
        bus_set_locked("Status   U-disk seen, not mounted", s_slots[slot].info.listing);
    }
    xSemaphoreGive(s_mux);

    ESP_LOGI(TAG, "U-disk %s %s  %s  %u MB  %s",
             mounted ? "mounted" : "seen",
             s_slots[slot].info.mount, s_slots[slot].info.product,
             (unsigned)s_slots[slot].info.size_mb, s_slots[slot].info.listing);
    return ESP_OK;
}

static void unmount_msc(msc_host_device_handle_t handle)
{
    int slot = find_slot_by_handle(handle);
    if (slot < 0) {
        ESP_LOGW(TAG, "MSC disconnect for unknown handle");
        return;
    }
    ESP_LOGI(TAG, "U-disk removed %s", s_slots[slot].info.mount);
    if (s_slots[slot].vfs_handle) {
        msc_host_vfs_unregister(s_slots[slot].vfs_handle);
    }
    if (s_slots[slot].msc_device) {
        msc_host_uninstall_device(s_slots[slot].msc_device);
    }
    memset(&s_slots[slot], 0, sizeof(s_slots[slot]));
    xSemaphoreTake(s_mux, portMAX_DELAY);
    ports_rebuild_locked();
    bus_set_locked("Status   U-disk unplugged", "Plug one U-disk into a USB port");
    xSemaphoreGive(s_mux);
}

static void msc_event_cb(const msc_host_event_t *event, void *arg)
{
    (void)arg;
    msc_msg_t msg = {0};
    if (event->event == MSC_DEVICE_CONNECTED) {
        ESP_LOGI(TAG, "MSC connected usb_addr=%u", event->device.address);
        msg.id = MSG_CONNECTED;
        msg.addr = event->device.address;
        xQueueSend(s_queue, &msg, portMAX_DELAY);
    } else if (event->event == MSC_DEVICE_DISCONNECTED) {
        ESP_LOGI(TAG, "MSC disconnected");
        msg.id = MSG_DISCONNECTED;
        msg.handle = event->device.handle;
        xQueueSend(s_queue, &msg, portMAX_DELAY);
    }
}

static void enum_event_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    (void)arg;
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        ESP_LOGI(TAG, "USB enumerated addr=%u", msg->new_dev.address);
        xSemaphoreTake(s_mux, portMAX_DELAY);
        if (s_slots[0].msc_device == NULL) {
            bus_set_locked("Status   USB enumerated", "Waiting for U-disk mount");
        }
        xSemaphoreGive(s_mux);
    } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_REMOVED) {
        ESP_LOGI(TAG, "USB removed addr=%u", msg->dev_removed.address);
        xSemaphoreTake(s_mux, portMAX_DELAY);
        if (s_slots[0].msc_device == NULL) {
            bus_set_locked("Status   USB unplugged", "Plug one U-disk into a USB port");
        }
        xSemaphoreGive(s_mux);
    }
}

static void usb_enum_task(void *arg)
{
    (void)arg;
    while (true) {
        usb_host_client_handle_events(s_enum_client, portMAX_DELAY);
    }
}

/* Read-only look at the HS root port. Separates "nothing electrically attached"
 * (conn=0) from "attached but enumeration failed" (conn=1). */
static usb_dwc_hprt_reg_t root_port_log(void)
{
    static uint32_t last = UINT32_MAX;
    static TickType_t last_tick;
    usb_dwc_hprt_reg_t p = { .val = USB_DWC_HS.hprt_reg.val };
    uint32_t key = p.prtconnsts | (p.prtena << 1) | (p.prtpwr << 2) |
                   (p.prtovrcurract << 3) | (p.prtspd << 4);
    TickType_t now = xTaskGetTickCount();
    if (key != last || (now - last_tick) > pdMS_TO_TICKS(10000)) {
        static const char *const speed[] = { "HS", "FS", "LS", "?" };
        last = key;
        last_tick = now;
        ESP_LOGI(TAG, "root port: pwr=%d conn=%d ena=%d speed=%s D+=%d D-=%d overcurrent=%d",
                 (int)p.prtpwr, (int)p.prtconnsts, (int)p.prtena,
                 p.prtena ? speed[p.prtspd] : "-",
                 (int)(p.prtlnsts & 1), (int)((p.prtlnsts >> 1) & 1),
                 (int)p.prtovrcurract);
    }
    return p;
}

static void usb_lib_task(void *arg)
{
    (void)arg;
    const usb_host_config_t host_config = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LOWMED,
        .enum_filter_cb = NULL,
        /* Controller 0 = HS OTG on the dedicated USB_DM/USB_DP pads (package
         * pins 49/50, not GPIO49/50). No GPIO mux is involved.
         * fsls_only is not supported by the USB HAL in this ESP-IDF version. */
        .peripheral_map = BIT0,
        .fsls_only = false,
    };
    esp_err_t err = usb_host_install(&host_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "usb_host_install failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }

    const msc_host_driver_config_t msc_config = {
        .create_backround_task = true,
        .task_priority = USB_HOST_PRIORITY,
        .stack_size = 8192,
        .callback = msc_event_cb,
    };
    err = msc_host_install(&msc_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "msc_host_install failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    const usb_host_client_config_t enum_cfg = {
        .is_synchronous = false,
        .max_num_event_msg = 8,
        .flags.notify_dev_removed = 1,
        .async.client_event_callback = enum_event_cb,
    };
    if (usb_host_client_register(&enum_cfg, &s_enum_client) == ESP_OK) {
        xTaskCreatePinnedToCore(usb_enum_task, "usb_enum", 4096, NULL, USB_HOST_PRIORITY, NULL, 0);
    }
    ESP_LOGI(TAG, "USB2.0 HS host + MSC ready (one U-disk, FAT32/exFAT)");

    int seen = -1;
    while (true) {
        uint32_t flags = 0;
        usb_host_lib_handle_events(pdMS_TO_TICKS(200), &flags);
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
        usb_host_lib_info_t info = {0};
        if (usb_host_lib_info(&info) != ESP_OK) {
            continue;
        }
        if (info.num_devices != seen) {
            seen = info.num_devices;
            ESP_LOGI(TAG, "USB devices=%d clients=%d", info.num_devices, info.num_clients);
        }

        usb_dwc_hprt_reg_t port = root_port_log();
        /* Only fully enumerated devices are listed. A hub or a non-storage
         * device that enumerated is healthy and must not be power-cycled. */
        uint8_t addrs[8];
        int enumerated = 0;
        (void)usb_host_device_addr_list_fill(sizeof(addrs), addrs, &enumerated);

        bool mounted = false;
        TickType_t now = xTaskGetTickCount();
        xSemaphoreTake(s_mux, portMAX_DELAY);
        mounted = s_slots[0].msc_device != NULL;
        if (info.num_devices > s_bus_devices) {
            s_seen_attach = true;
            s_attach_tick = now;
            if (!s_retrying) {
                s_enum_retries = 0;
            }
            s_retrying = false;
            if (!mounted) {
                bus_set_locked("Status   USB plugged", "Enumerating");
            }
        } else if (info.num_devices == 0 && s_bus_devices > 0) {
            if (!s_root_off && !mounted) {
                bus_set_locked(s_seen_attach ? "Status   USB unplugged" : "Status   no USB device",
                               "Plug one U-disk into a USB port");
                s_enum_retries = 0;
                s_retrying = false;
            }
        } else if (info.num_devices == 0 && !s_root_off && s_retrying && !mounted &&
                   (now - s_attach_tick) > pdMS_TO_TICKS(1500)) {
            bus_set_locked("Status   USB unplugged", "Plug one U-disk into a USB port");
            s_enum_retries = 0;
            s_retrying = false;
        } else if (info.num_devices > 0 && enumerated == 0 && !mounted && s_seen_attach && !s_root_off) {
            TickType_t age = now - s_attach_tick;
            if (age > pdMS_TO_TICKS(1500)) {
                bus_set_locked("Status   USB plugged, enumerate failed",
                               "Hub or U-disk did not answer");
            }
        }
        if (info.num_devices == 0 && !mounted && !s_root_off && !s_retrying) {
            snprintf(s_bus_detail, sizeof(s_bus_detail),
                     "Plug one U-disk   power %d  attach %d  D+ %d  D- %d",
                     (int)port.prtpwr, (int)port.prtconnsts,
                     (int)(port.prtlnsts & 1), (int)((port.prtlnsts >> 1) & 1));
        }
        s_bus_devices = info.num_devices;
        bool retry = !s_root_off && info.num_devices > 0 && enumerated == 0 &&
                     !mounted && s_seen_attach &&
                     s_enum_retries < 3 &&
                     (now - s_attach_tick) > pdMS_TO_TICKS(2500);
        if (retry) {
            s_enum_retries++;
            s_retrying = true;
            s_root_off = true;
            s_root_off_tick = now;
            bus_set_locked("Status   USB plugged", "Retrying enumerate");
        }
        bool power_on = s_root_off && (now - s_root_off_tick) > pdMS_TO_TICKS(1000);
        xSemaphoreGive(s_mux);

        /* A failed first descriptor leaves the port disabled until the
         * device is replugged. Power-cycling the root port retries it.
         * Keep handling host events while the port is off. */
        if (retry) {
            ESP_LOGW(TAG, "USB enumerate retry %d", s_enum_retries);
            (void)usb_host_lib_set_root_port_power(false);
        } else if (power_on) {
            /* Fails while the old device is still being freed. Stay in the
             * off state and try again, or the port would remain dead. */
            err = usb_host_lib_set_root_port_power(true);
            xSemaphoreTake(s_mux, portMAX_DELAY);
            if (err == ESP_OK) {
                s_root_off = false;
                s_attach_tick = now;
            } else {
                s_root_off_tick = now;
            }
            xSemaphoreGive(s_mux);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "root port power on: %s, will retry", esp_err_to_name(err));
            }
        }
    }
}

static void usb_msc_task(void *arg)
{
    (void)arg;
    msc_msg_t msg;
    while (true) {
        if (xQueueReceive(s_queue, &msg, portMAX_DELAY) != pdPASS) {
            continue;
        }
        if (msg.id == MSG_CONNECTED) {
            mount_msc(msg.addr);
        } else if (msg.id == MSG_DISCONNECTED) {
            unmount_msc(msg.handle);
        }
    }
}

esp_err_t usb_ports_init(void)
{
    s_mux = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(8, sizeof(msc_msg_t));
    if (s_mux == NULL || s_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }

    xTaskCreatePinnedToCore(usb_lib_task, "usb_lib", 8192, NULL, USB_HOST_PRIORITY, NULL, 0);
    xTaskCreatePinnedToCore(usb_msc_task, "usb_msc", 8192, NULL, USB_HOST_PRIORITY, NULL, 0);
    return ESP_OK;
}

void usb_ports_snapshot(usb_port_dev_t out[USB_PORT_SLOTS], int *count)
{
    if (s_mux == NULL) {
        if (out) {
            memset(out, 0, sizeof(usb_port_dev_t) * USB_PORT_SLOTS);
        }
        if (count) {
            *count = 0;
        }
        return;
    }
    int n = 0;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    memcpy(out, s_ports, sizeof(s_ports));
    for (int i = 0; i < USB_PORT_SLOTS; i++) {
        if (out[i].connected) {
            n++;
        }
    }
    xSemaphoreGive(s_mux);
    if (count) {
        *count = n;
    }
}

void usb_ports_bus_text(char *status, size_t status_len, char *detail, size_t detail_len)
{
    if (s_mux == NULL) {
        if (status && status_len) {
            copy_text(status, status_len, "Status   USB not started");
        }
        if (detail && detail_len) {
            detail[0] = 0;
        }
        return;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (status && status_len) {
        copy_text(status, status_len, s_bus_status);
    }
    if (detail && detail_len) {
        copy_text(detail, detail_len, s_bus_detail);
    }
    xSemaphoreGive(s_mux);
}
