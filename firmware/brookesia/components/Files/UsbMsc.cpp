/*
 * USB HS host for the Type-A ports. Same controller and MSC flow as
 * project/main/usb_ports.c: peripheral 0, one disk, FAT/exFAT via FatFs.
 */
#include "UsbMsc.hpp"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "soc/usb_dwc_struct.h"
#include "usb/msc_host.h"
#include "usb/msc_host_vfs.h"
#include "usb/usb_host.h"
#include "usb/uvc_host.h"

static const char *TAG = "UsbMsc";
static const char *MOUNT = "/usb0";

static SemaphoreHandle_t s_mux;
static QueueHandle_t s_queue;
static msc_host_device_handle_t s_device;
static msc_host_vfs_handle_t s_vfs;
static bool s_mounted;
static bool s_present;
static bool s_uvc_present;
static uint8_t s_uvc_addr;
static uint8_t s_uvc_stream;
static char s_product[40];
static char s_status[48];

struct MscMsg {
    int id;
    uint8_t addr;
    msc_host_device_handle_t handle;
};

static void set_product(const wchar_t *src)
{
    size_t i = 0;
    if (!src) {
        s_product[0] = 0;
        return;
    }
    while (src[i] && i + 1 < sizeof(s_product)) {
        wchar_t c = src[i];
        s_product[i] = (c >= 32 && c < 127) ? (char)c : '?';
        i++;
    }
    s_product[i] = 0;
}

static void mount_disk(uint8_t addr)
{
    if (s_device) {
        ESP_LOGW(TAG, "U-disk already mounted, ignore addr %u", addr);
        return;
    }
    esp_err_t err = msc_host_install_device(addr, &s_device);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "install device: %s", esp_err_to_name(err));
        s_device = NULL;
        xSemaphoreTake(s_mux, portMAX_DELAY);
        s_present = true;
        s_mounted = false;
        snprintf(s_status, sizeof(s_status), "USB open failed");
        xSemaphoreGive(s_mux);
        return;
    }
    const esp_vfs_fat_mount_config_t cfg = {
        .format_if_mount_failed = false,
        .max_files = 6,
        .allocation_unit_size = 8192,
    };
    err = msc_host_vfs_register(s_device, MOUNT, &cfg, &s_vfs);
    msc_host_device_info_t info = {};
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_present = true;
    if (err == ESP_OK) {
        s_mounted = true;
        if (msc_host_get_device_info(s_device, &info) == ESP_OK) {
            set_product(info.iProduct);
        }
        if (!s_product[0]) {
            snprintf(s_product, sizeof(s_product), "U-disk");
        }
        snprintf(s_status, sizeof(s_status), "%s", s_product);
        ESP_LOGI(TAG, "mounted %s (%s)", MOUNT, s_product);
    } else {
        s_mounted = false;
        s_vfs = NULL;
        snprintf(s_status, sizeof(s_status), "Need FAT32 or exFAT");
        ESP_LOGW(TAG, "mount %s failed: %s (FAT32/exFAT required)", MOUNT, esp_err_to_name(err));
    }
    xSemaphoreGive(s_mux);
    if (err != ESP_OK) {
        msc_host_uninstall_device(s_device);
        s_device = NULL;
    }
}

static void unmount_disk(msc_host_device_handle_t handle)
{
    if (!s_device || s_device != handle) {
        xSemaphoreTake(s_mux, portMAX_DELAY);
        s_present = false;
        s_mounted = false;
        s_product[0] = 0;
        s_status[0] = 0;
        xSemaphoreGive(s_mux);
        return;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_present = false;
    s_mounted = false;
    s_product[0] = 0;
    s_status[0] = 0;
    xSemaphoreGive(s_mux);
    if (s_vfs) {
        msc_host_vfs_unregister(s_vfs);
        s_vfs = NULL;
    }
    msc_host_uninstall_device(s_device);
    s_device = NULL;
    ESP_LOGI(TAG, "U-disk removed");
}

static void msc_cb(const msc_host_event_t *event, void *arg)
{
    (void)arg;
    uint8_t addr = 0;
    msc_host_device_handle_t handle = NULL;
    int id = 0;
    // The event enum lives inside the struct, so C++ needs the qualified names.
    if (event->event == msc_host_event_t::MSC_DEVICE_CONNECTED) {
        id = 1;
        addr = event->device.address;
    } else if (event->event == msc_host_event_t::MSC_DEVICE_DISCONNECTED) {
        id = 2;
        handle = event->device.handle;
    } else {
        return;
    }
    MscMsg msg = {id, addr, handle};
    xQueueSend(s_queue, &msg, portMAX_DELAY);
}

static void uvc_driver_cb(const uvc_host_driver_event_data_t *event, void *arg)
{
    (void)arg;
    if (!event || event->type != UVC_HOST_DRIVER_EVENT_DEVICE_CONNECTED) {
        return;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_uvc_present = true;
    s_uvc_addr = event->device_connected.dev_addr;
    s_uvc_stream = event->device_connected.uvc_stream_index;
    xSemaphoreGive(s_mux);
    ESP_LOGI(TAG, "USB camera addr=%u stream=%u formats=%u",
             event->device_connected.dev_addr,
             event->device_connected.uvc_stream_index,
             (unsigned)event->device_connected.frame_info_num);
}

static void usb_lib_task(void *arg)
{
    (void)arg;
    const usb_host_config_t host = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LOWMED,
        .peripheral_map = 1, /* HS OTG, same as project/ */
    };
    esp_err_t err = usb_host_install(&host);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "usb_host_install: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    const msc_host_driver_config_t msc = {
        .create_backround_task = true,
        .task_priority = 5,
        .stack_size = 8192,
        .callback = msc_cb,
    };
    err = msc_host_install(&msc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "msc_host_install: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    const uvc_host_driver_config_t uvc = {
        .driver_task_stack_size = 6144,
        .driver_task_priority = 14,
        .xCoreID = 0,
        .create_background_task = true,
        .event_cb = uvc_driver_cb,
        .user_ctx = NULL,
    };
    err = uvc_host_install(&uvc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "uvc_host_install: %s", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "USB HS host ready");

    int seen = -1;
    int retries = 0;
    bool root_off = false;
    TickType_t attach_tick = 0;
    TickType_t root_off_tick = 0;
    while (true) {
        uint32_t flags = 0;
        usb_host_lib_handle_events(pdMS_TO_TICKS(200), &flags);
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
        usb_host_lib_info_t info = {};
        if (usb_host_lib_info(&info) != ESP_OK) {
            continue;
        }
        if (info.num_devices != seen) {
            seen = info.num_devices;
            attach_tick = xTaskGetTickCount();
            retries = 0;
            if (info.num_devices == 0) {
                xSemaphoreTake(s_mux, portMAX_DELAY);
                s_uvc_present = false;
                s_uvc_addr = 0;
                s_uvc_stream = 0;
                xSemaphoreGive(s_mux);
            }
            ESP_LOGI(TAG, "USB devices=%d clients=%d", info.num_devices, info.num_clients);
        }

        usb_dwc_hprt_reg_t port = { .val = USB_DWC_HS.hprt_reg.val };
        bool mounted = usb_msc_mounted();
        bool camera = usb_uvc_camera_present();
        TickType_t now = xTaskGetTickCount();
        /* A failed first descriptor leaves the port disabled until the
         * device is replugged. Power-cycling the root port retries it.
         * A camera enumerates without mounting as a disk, so do not treat
         * a live UVC device as a failed U-disk. */
        bool retry = !root_off && info.num_devices > 0 && !mounted && !camera &&
                     retries < 3 && (now - attach_tick) > pdMS_TO_TICKS(2500);
        if (retry) {
            retries++;
            root_off = true;
            root_off_tick = now;
            ESP_LOGW(TAG, "USB enumerate retry %d  pwr=%d conn=%d",
                     retries, (int)port.prtpwr, (int)port.prtconnsts);
            (void)usb_host_lib_set_root_port_power(false);
        } else if (root_off && (now - root_off_tick) > pdMS_TO_TICKS(1000)) {
            err = usb_host_lib_set_root_port_power(true);
            if (err == ESP_OK) {
                root_off = false;
                attach_tick = now;
            } else {
                root_off_tick = now;
                ESP_LOGW(TAG, "root port power on: %s, will retry", esp_err_to_name(err));
            }
        }
    }
}

static void msc_task(void *arg)
{
    (void)arg;
    MscMsg msg;
    while (true) {
        if (xQueueReceive(s_queue, &msg, portMAX_DELAY) != pdPASS) {
            continue;
        }
        if (msg.id == 1) {
            mount_disk(msg.addr);
        } else {
            unmount_disk(msg.handle);
        }
    }
}

void usb_msc_start(void)
{
    if (s_mux) {
        return;
    }
    s_mux = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(8, sizeof(MscMsg));
    if (!s_mux || !s_queue) {
        ESP_LOGE(TAG, "USB MSC alloc failed");
        return;
    }
    xTaskCreatePinnedToCore(usb_lib_task, "usb_lib", 8192, NULL, 15, NULL, 0);
    xTaskCreatePinnedToCore(msc_task, "usb_msc", 6144, NULL, 6, NULL, 0);
}

bool usb_uvc_camera_present(void)
{
    if (!s_mux) {
        return false;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    bool present = s_uvc_present;
    xSemaphoreGive(s_mux);
    return present;
}

bool usb_uvc_camera_info(uint8_t *addr, uint8_t *stream_index)
{
    if (!s_mux) {
        return false;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    bool present = s_uvc_present && s_uvc_addr != 0;
    if (present) {
        if (addr) {
            *addr = s_uvc_addr;
        }
        if (stream_index) {
            *stream_index = s_uvc_stream;
        }
    }
    xSemaphoreGive(s_mux);
    return present;
}

bool usb_msc_mounted(void)
{
    if (!s_mux) {
        return false;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    bool mounted = s_mounted;
    xSemaphoreGive(s_mux);
    return mounted;
}

void usb_msc_product(char *dst, size_t len)
{
    if (!dst || !len) {
        return;
    }
    dst[0] = 0;
    if (!s_mux) {
        return;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    strlcpy(dst, s_product, len);
    xSemaphoreGive(s_mux);
}

void usb_msc_status(char *dst, size_t len)
{
    if (!dst || !len) {
        return;
    }
    dst[0] = 0;
    if (!s_mux) {
        return;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (s_present) {
        strlcpy(dst, s_status[0] ? s_status : "USB drive", len);
    }
    xSemaphoreGive(s_mux);
}
