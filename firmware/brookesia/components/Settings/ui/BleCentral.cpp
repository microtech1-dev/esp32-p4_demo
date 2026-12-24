#include "BleCentral.hpp"
#include "../Settings.hpp"

#include <atomic>
#include <mutex>
#include <stdio.h>
#include <string.h>

#include "esp_bluedroid_hci.h"
#include "esp_bt_main.h"
#include "esp_check.h"
#include "esp_gap_ble_api.h"
#include "esp_gattc_api.h"
#include "esp_hosted.h"
#include "esp_hosted_bluedroid.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace esp_brookesia::apps::ble {

static const char *TAG = "BleCentral";

static constexpr size_t MAX_DEVICES = 32;
// 10 s of continuous scan. Phones advertise slowly and often only while the
// Bluetooth screen is open, so a 2 s window misses them.
static constexpr uint32_t SCAN_DURATION_10MS = 1000;
static constexpr int64_t SCAN_GUARD_US = 12LL * 1000 * 1000;
static constexpr int64_t CONNECT_TIMEOUT_US = 12LL * 1000 * 1000;
static constexpr int64_t SCAN_STOP_WAIT_US = 1500LL * 1000;
static constexpr const char *LOCAL_NAME = "MGD-ESP32-P4";

// Guards everything below. Never held across a Bluedroid call: those post to the
// BTC task, whose callbacks take this same lock.
static std::mutex s_lock;
static Stack s_stack = Stack::Off;
static Link s_link = Link::None;
static bool s_enabled = false;
static bool s_scan_requested = false;
static bool s_radio_yield = false;
static std::atomic<bool> s_params_ready{false};
static bool s_scanning = false;
static bool s_stopping = false;
static uint32_t s_reports = 0;
static bool s_connect_failed = false;
static bool s_has_next = false;
static bool s_open_after_scan_stop = false;
static uint32_t s_scan_id = 0;
static int64_t s_scan_since = 0;
static int64_t s_connect_since = 0;
static int64_t s_scan_stop_since = 0;
static size_t s_count = 0;
static Device s_devices[MAX_DEVICES];
static Device s_peer = {};
static Device s_next = {};
static esp_gatt_if_t s_gattc_if = ESP_GATT_IF_NONE;

static bool same_addr(const uint8_t *a, const uint8_t *b)
{
    return memcmp(a, b, sizeof(esp_bd_addr_t)) == 0;
}

// Unnamed advertisers stay in the list. Phones often omit the name until the
// scan response arrives, and that response is a separate report.
static void remember(esp_ble_gap_ext_adv_report_t &report)
{
    uint8_t len = 0;
    uint8_t *name = esp_ble_resolve_adv_data_by_type(
        report.adv_data, report.adv_data_len, ESP_BLE_AD_TYPE_NAME_CMPL, &len);
    if (!name || !len) {
        name = esp_ble_resolve_adv_data_by_type(
            report.adv_data, report.adv_data_len, ESP_BLE_AD_TYPE_NAME_SHORT, &len);
    }
    std::lock_guard<std::mutex> guard(s_lock);
    s_reports++;
    if (!s_scanning) {
        return;
    }
    const bool named = name && len && name[0] != '\0';
    // HCI LE Extended Advertising Report: bit 0 is connectable, including
    // legacy ADV_IND. A name in a scan response alone is not sufficient.
    const bool connectable = (report.event_type & ESP_BLE_ADV_REPORT_EXT_ADV_IND) && report.addr_type != 0xff;
    for (size_t i = 0; i < s_count; i++) {
        if (s_devices[i].addr_type == report.addr_type && same_addr(s_devices[i].bda, report.addr)) {
            s_devices[i].rssi = report.rssi;
            s_devices[i].connectable |= connectable;
            // A later scan response may carry the name the first report lacked.
            if (named && s_devices[i].name[0] == '\0') {
                snprintf(s_devices[i].name, sizeof(s_devices[i].name), "%.*s", (int)len, (const char *)name);
            }
            return;
        }
    }
    size_t slot = s_count;
    if (s_count >= MAX_DEVICES) {
        // Prefer a named phone or accessory over the weakest unnamed beacon.
        size_t weakest = 0;
        for (size_t i = 1; i < s_count; i++) {
            const bool weaker_unnamed = s_devices[i].name[0] == '\0' &&
                (s_devices[weakest].name[0] != '\0' || s_devices[i].rssi < s_devices[weakest].rssi);
            if (weaker_unnamed) {
                weakest = i;
            }
        }
        if (s_devices[weakest].name[0] != '\0' && !named) {
            return;
        }
        if (!named && report.rssi <= s_devices[weakest].rssi) {
            return;
        }
        slot = weakest;
    } else {
        s_count++;
    }
    Device &device = s_devices[slot];
    memcpy(device.bda, report.addr, sizeof(device.bda));
    device.addr_type = report.addr_type;
    device.rssi = report.rssi;
    device.connectable = connectable;
    device.name[0] = '\0';
    if (named) {
        snprintf(device.name, sizeof(device.name), "%.*s", (int)len, (const char *)name);
    }
    ESP_LOGI(TAG, "Found %s %02x:%02x:%02x:%02x:%02x:%02x rssi %d",
             named ? device.name : "unnamed",
             device.bda[0], device.bda[1], device.bda[2],
             device.bda[3], device.bda[4], device.bda[5], device.rssi);
}

static void begin_open();

static void finish_scan_stop(bool success)
{
    bool open_now = false;
    {
        std::lock_guard<std::mutex> guard(s_lock);
        if (!s_stopping) {
            return;
        }
        s_stopping = false;
        if (!success && s_open_after_scan_stop) {
            s_link = Link::None;
            s_connect_failed = true;
            s_open_after_scan_stop = false;
        } else if (s_open_after_scan_stop && !s_radio_yield) {
            s_open_after_scan_stop = false;
            open_now = true;
        }
    }
    if (open_now) {
        begin_open();
    }
}

// Mark the stop pending under the same lock that protects start_scan().
static void mark_stopping()
{
    s_scanning = false;
    s_stopping = true;
    s_scan_stop_since = esp_timer_get_time();
}

static void request_scan_stop()
{
    esp_err_t ret = esp_ble_gap_stop_ext_scan();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Scan stop: %s", esp_err_to_name(ret));
        finish_scan_stop(false);
    }
}

static void gap_cb(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_GAP_BLE_EXT_ADV_REPORT_EVT:
        remember(param->ext_adv_report.params);
        break;
    case ESP_GAP_BLE_SET_EXT_SCAN_PARAMS_COMPLETE_EVT:
        if (param->set_ext_scan_params.status != ESP_BT_STATUS_SUCCESS) {
            ESP_LOGW(TAG, "Scan params status %d", param->set_ext_scan_params.status);
        } else {
            std::lock_guard<std::mutex> guard(s_lock);
            s_params_ready = true;
        }
        break;
    case ESP_GAP_BLE_EXT_SCAN_START_COMPLETE_EVT:
        if (param->ext_scan_start.status != ESP_BT_STATUS_SUCCESS) {
            ESP_LOGW(TAG, "Scan start status %d", param->ext_scan_start.status);
            std::lock_guard<std::mutex> guard(s_lock);
            s_scanning = false;
        }
        break;
    case ESP_GAP_BLE_EXT_SCAN_STOP_COMPLETE_EVT:
        ESP_LOGI(TAG, "Extended scan stop status %d", param->ext_scan_stop.status);
        finish_scan_stop(param->ext_scan_stop.status == ESP_BT_STATUS_SUCCESS);
        break;
    case ESP_GAP_BLE_SCAN_TIMEOUT_EVT: {
        size_t count = 0;
        uint32_t reports = 0;
        {
            std::lock_guard<std::mutex> guard(s_lock);
            s_scanning = false;
            count = s_count;
            reports = s_reports;
        }
        ESP_LOGI(TAG, "Scan done, %u devices, %u reports", (unsigned)count, (unsigned)reports);
        finish_scan_stop(true);
        break;
    }
    case ESP_GAP_BLE_SEC_REQ_EVT:
        esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr, true);
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT:
        if (param->ble_security.auth_cmpl.success) {
            ESP_LOGI(TAG, "Pairing complete");
        } else {
            ESP_LOGW(TAG, "Pairing failed, reason 0x%x", param->ble_security.auth_cmpl.fail_reason);
        }
        break;
    default:
        break;
    }
}

static void on_open(const esp_ble_gattc_cb_param_t::gattc_open_evt_param &open)
{
    bool stale = false;
    {
        std::lock_guard<std::mutex> guard(s_lock);
        if (s_link == Link::Connecting && same_addr(open.remote_bda, s_peer.bda)) {
            s_link = open.status == ESP_GATT_OK ? Link::Connected : Link::None;
            s_connect_failed = open.status != ESP_GATT_OK;
        } else {
            // Completed after it was cancelled or timed out.
            stale = open.status == ESP_GATT_OK;
        }
    }
    ESP_LOGI(TAG, "Open status 0x%x%s", open.status, stale ? " (stale, closing)" : "");
    if (!stale && open.status == ESP_GATT_OK) {
        esp_ble_conn_update_params_t params = {};
        memcpy(params.bda, open.remote_bda, sizeof(params.bda));
        params.min_int = 0x18;
        params.max_int = 0x28;
        params.latency = 0;
        params.timeout = 400;
        esp_ble_gap_update_conn_params(&params);
    }
    if (stale) {
        esp_bd_addr_t bda;
        memcpy(bda, open.remote_bda, sizeof(bda));
        esp_ble_gap_disconnect(bda);
    }
}

static void on_disconnect(const esp_ble_gattc_cb_param_t::gattc_disconnect_evt_param &disc)
{
    Device next = {};
    bool connect_next = false;
    {
        std::lock_guard<std::mutex> guard(s_lock);
        if (s_link == Link::None || !same_addr(disc.remote_bda, s_peer.bda)) {
            return;
        }
        s_connect_failed = s_link == Link::Connecting;
        s_link = Link::None;
        connect_next = s_has_next;
        s_has_next = false;
        next = s_next;
    }
    ESP_LOGI(TAG, "Disconnected, reason 0x%x", disc.reason);
    if (connect_next) {
        connect(next);
    }
}

static void gattc_cb(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if, esp_ble_gattc_cb_param_t *param)
{
    switch (event) {
    case ESP_GATTC_REG_EVT:
        if (param->reg.status == ESP_GATT_OK) {
            std::lock_guard<std::mutex> guard(s_lock);
            s_gattc_if = gattc_if;
        } else {
            ESP_LOGE(TAG, "GATT client register status 0x%x", param->reg.status);
        }
        break;
    case ESP_GATTC_OPEN_EVT:
        on_open(param->open);
        break;
    case ESP_GATTC_DISCONNECT_EVT:
        on_disconnect(param->disconnect);
        break;
    default:
        break;
    }
}

// Just Works pairing with bonding: the page has no passkey entry.
static esp_err_t set_security()
{
    uint8_t auth_req = ESP_LE_AUTH_BOND;
    uint8_t io_cap = ESP_IO_CAP_NONE;
    uint8_t key_size = 16;
    uint8_t keys = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    const struct {
        esp_ble_sm_param_t param;
        uint8_t *value;
    } settings[] = {
        {ESP_BLE_SM_AUTHEN_REQ_MODE, &auth_req},
        {ESP_BLE_SM_IOCAP_MODE, &io_cap},
        {ESP_BLE_SM_MAX_KEY_SIZE, &key_size},
        {ESP_BLE_SM_SET_INIT_KEY, &keys},
        {ESP_BLE_SM_SET_RSP_KEY, &keys},
    };
    for (const auto &setting : settings) {
        ESP_RETURN_ON_ERROR(
            esp_ble_gap_set_security_param(setting.param, setting.value, sizeof(uint8_t)),
            TAG, "Security param %d", (int)setting.param);
    }
    return ESP_OK;
}

// Each stage is remembered so a retry after a failure resumes where it stopped.
static esp_err_t init_stack()
{
    static bool controller_inited = false;
    static bool controller_enabled = false;
    static bool hci_attached = false;
    static bool host_inited = false;
    static bool host_enabled = false;

    if (!controller_inited) {
        ESP_RETURN_ON_ERROR(esp_hosted_bt_controller_init(), TAG, "C6 controller init");
        controller_inited = true;
    }
    if (!controller_enabled) {
        ESP_RETURN_ON_ERROR(esp_hosted_bt_controller_enable(), TAG, "C6 controller enable");
        controller_enabled = true;
    }
    if (!hci_attached) {
        // The P4 has no controller of its own, so HCI must be attached first.
        hosted_hci_bluedroid_open();
        esp_bluedroid_hci_driver_operations_t ops = {};
        ops.send = hosted_hci_bluedroid_send;
        ops.check_send_available = hosted_hci_bluedroid_check_send_available;
        ops.register_host_callback = hosted_hci_bluedroid_register_host_callback;
        ESP_RETURN_ON_ERROR(esp_bluedroid_attach_hci_driver(&ops), TAG, "HCI attach");
        hci_attached = true;
    }
    if (!host_inited) {
        esp_bluedroid_config_t cfg = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
        ESP_RETURN_ON_ERROR(esp_bluedroid_init_with_cfg(&cfg), TAG, "Bluedroid init");
        host_inited = true;
    }
    if (!host_enabled) {
        ESP_RETURN_ON_ERROR(esp_bluedroid_enable(), TAG, "Bluedroid enable");
        host_enabled = true;
    }

    ESP_RETURN_ON_ERROR(esp_ble_gap_register_callback(gap_cb), TAG, "GAP callback");
    ESP_RETURN_ON_ERROR(esp_ble_gattc_register_callback(gattc_cb), TAG, "GATTC callback");
    esp_err_t ret = esp_ble_gap_set_device_name(LOCAL_NAME);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Set local name: %s", esp_err_to_name(ret));
    }
    ESP_RETURN_ON_ERROR(set_security(), TAG, "Security setup");

    esp_ble_ext_scan_params_t scan = {};
    scan.own_addr_type = BLE_ADDR_TYPE_PUBLIC;
    scan.filter_policy = BLE_SCAN_FILTER_ALLOW_ALL;
    // Active scan so names that live in the scan response are visible.
    // A wider window than the Wi-Fi coexistence default, so a phone that
    // advertises only while its Bluetooth page is open is still caught.
    // Wi-Fi scan and connect still pause this scan through yieldRadio().
    scan.scan_duplicate = BLE_SCAN_DUPLICATE_DISABLE;
    scan.cfg_mask = ESP_BLE_GAP_EXT_SCAN_CFG_UNCODE_MASK;
    scan.uncoded_cfg.scan_type = BLE_SCAN_TYPE_ACTIVE;
    scan.uncoded_cfg.scan_interval = 0x80;
    scan.uncoded_cfg.scan_window = 0x40;
    ESP_RETURN_ON_ERROR(esp_ble_gap_set_ext_scan_params(&scan), TAG, "Scan params");
    for (int i = 0; i < 50 && !s_params_ready; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (!s_params_ready) {
        ESP_LOGW(TAG, "Scan params were not confirmed");
    }

    return esp_ble_gattc_app_register(0);
}

static void init_task(void *arg)
{
    (void)arg;
    esp_err_t ret = Settings::requestInstance(true, false)->ensureWirelessReady();
    if (ret == ESP_OK) {
        ret = init_stack();
    }
    ESP_LOGI(TAG, "Bluetooth start: %s", esp_err_to_name(ret));

    bool scan_now = false;
    {
        std::lock_guard<std::mutex> guard(s_lock);
        s_stack = ret == ESP_OK ? Stack::Ready : Stack::Failed;
        scan_now = ret == ESP_OK && s_scan_requested;
    }
    if (scan_now) {
        scan();
    }
    vTaskDelete(NULL);
}

void enable()
{
    bool start_task = false;
    {
        std::lock_guard<std::mutex> guard(s_lock);
        s_enabled = true;
        if (s_stack == Stack::Starting || s_stack == Stack::Ready) {
            return;
        }
        s_stack = Stack::Starting;
        start_task = true;
    }
    if (start_task && xTaskCreatePinnedToCore(init_task, "ble_init", 6 * 1024, NULL, 5, NULL, 0) != pdPASS) {
        ESP_LOGE(TAG, "Create init task failed");
        std::lock_guard<std::mutex> guard(s_lock);
        s_stack = Stack::Failed;
    }
}

void start()
{
    bool ready = false;
    {
        std::lock_guard<std::mutex> guard(s_lock);
        s_scan_requested = true;
        ready = s_stack == Stack::Ready;
    }
    enable();
    if (ready) {
        scan();
    }
}

void stop()
{
    {
        std::lock_guard<std::mutex> guard(s_lock);
        s_enabled = false;
        s_scan_requested = false;
        s_has_next = false;
        s_connect_failed = false;
    }
    stopScan();
    disconnect();
}

static void start_scan(bool reset_list)
{
    {
        std::lock_guard<std::mutex> guard(s_lock);
        if (!s_scan_requested || s_stack != Stack::Ready || s_scanning || s_stopping || s_link == Link::Connecting ||
            s_radio_yield || s_open_after_scan_stop) {
            return;
        }
        s_scanning = true;
        s_connect_failed = false;
        s_scan_since = esp_timer_get_time();
        if (reset_list) {
            s_count = 0;
            s_reports = 0;
            s_scan_id++;
        }
    }
    // Duration is in 10 ms units. Period 0 keeps this one window continuous.
    esp_err_t ret = esp_ble_gap_start_ext_scan(SCAN_DURATION_10MS, 0);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Scan start: %s", esp_err_to_name(ret));
        std::lock_guard<std::mutex> guard(s_lock);
        s_scanning = false;
    }
}

void scan()
{
    start_scan(true);
}

void stopScan()
{
    {
        std::lock_guard<std::mutex> guard(s_lock);
        // Leaving Settings stops discovery, not Bluetooth or an existing link.
        s_scan_requested = false;
        if (!s_scanning) {
            return;
        }
        mark_stopping();
    }
    request_scan_stop();
}

// Do not mix extended scan commands and legacy LE Create Connection (0x200d).
// The C6 must use LE Extended Create Connection even for legacy advertisers.
static void begin_open()
{
    esp_ble_gatt_creat_conn_params_t params = {};
    esp_gatt_if_t gattc_if = ESP_GATT_IF_NONE;
    Device peer = {};
    {
        std::lock_guard<std::mutex> guard(s_lock);
        if (s_link != Link::Connecting || s_gattc_if == ESP_GATT_IF_NONE) {
            return;
        }
        gattc_if = s_gattc_if;
        peer = s_peer;
    }

    memcpy(params.remote_bda, peer.bda, sizeof(params.remote_bda));
    params.remote_addr_type = static_cast<esp_ble_addr_type_t>(peer.addr_type);
    params.own_addr_type = BLE_ADDR_TYPE_PUBLIC;
    params.is_direct = true;
    params.is_aux = true;
    // Match the uncoded primary PHY used by our scan. Leave half of each
    // 40 ms initiation window available for the C6's Wi-Fi traffic.
    esp_ble_conn_params_t phy = {};
    phy.scan_interval = 0x40;
    phy.scan_window = 0x20;
    phy.interval_min = 0x18;
    phy.interval_max = 0x28;
    phy.supervision_timeout = 400;
    params.phy_mask = ESP_BLE_PHY_1M_PREF_MASK;
    params.phy_1m_conn_params = &phy;
    ESP_LOGI(TAG, "BLE extended open: addr_type=%u rssi=%d", peer.addr_type, peer.rssi);
    esp_err_t ret = esp_ble_gattc_enh_open(gattc_if, &params);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Open: %s", esp_err_to_name(ret));
        std::lock_guard<std::mutex> guard(s_lock);
        s_link = Link::None;
        s_connect_failed = true;
    }
}

void connect(const Device &device)
{
    bool was_scanning = false;
    bool wait = false;
    bool replace = false;
    {
        std::lock_guard<std::mutex> guard(s_lock);
        if (!device.connectable || s_stack != Stack::Ready || s_gattc_if == ESP_GATT_IF_NONE || s_link == Link::Connecting) {
            return;
        }
        if (s_link == Link::Connected) {
            if (same_addr(device.bda, s_peer.bda)) {
                return;
            }
            // One link at a time: on_disconnect() continues with this device.
            s_next = device;
            s_has_next = true;
            replace = true;
        } else {
            s_link = Link::Connecting;
            s_connect_failed = false;
            s_connect_since = esp_timer_get_time();
            s_peer = device;
            was_scanning = s_scanning;
            if (was_scanning) {
                mark_stopping();
            }
            wait = s_open_after_scan_stop = s_stopping || s_radio_yield;
            s_scan_requested = false;
        }
    }
    if (replace) {
        disconnect();
        return;
    }
    if (was_scanning) {
        request_scan_stop();
    } else if (!wait) {
        begin_open();
    }
}

static void cancel_open(const uint8_t *bda, esp_gatt_if_t gattc_if)
{
    esp_ble_gattc_cancel_open_params_t params = {};
    params.gattc_if = gattc_if;
    memcpy(params.remote_bda, bda, sizeof(params.remote_bda));
    esp_ble_gattc_cancel_open(&params);
}

void disconnect()
{
    esp_bd_addr_t bda;
    esp_gatt_if_t gattc_if;
    Link link;
    {
        std::lock_guard<std::mutex> guard(s_lock);
        link = s_link;
        gattc_if = s_gattc_if;
        memcpy(bda, s_peer.bda, sizeof(bda));
        if (link == Link::Connecting) {
            s_link = Link::None;
            if (s_open_after_scan_stop) {
                s_open_after_scan_stop = false;
                return; // No GATT request has been submitted yet.
            }
        }
    }
    if (link == Link::Connected) {
        esp_ble_gap_disconnect(bda); // s_link follows from on_disconnect()
    } else if (link == Link::Connecting) {
        cancel_open(bda, gattc_if);
    }
}

void yieldRadio(bool yield)
{
    bool resume = false;
    bool stop = false;
    {
        std::lock_guard<std::mutex> guard(s_lock);
        s_radio_yield = yield;
        if (yield && s_scanning) {
            mark_stopping();
            stop = true;
        } else if (!yield && s_scan_requested && s_stack == Stack::Ready &&
                   s_link != Link::Connecting && !s_scanning) {
            resume = true;
        }
    }
    if (stop) {
        request_scan_stop();
        ESP_LOGI(TAG, "BLE scan paused for Wi-Fi");
    } else if (resume) {
        scan();
    }
}

void poll()
{
    const int64_t now = esp_timer_get_time();
    bool scan_expired = false;
    bool stop_expired = false;
    bool connect_expired = false;
    bool open_now = false;
    bool scan_again = false;
    esp_bd_addr_t bda;
    esp_gatt_if_t gattc_if;
    {
        std::lock_guard<std::mutex> guard(s_lock);
        if (s_scanning && now - s_scan_since > SCAN_GUARD_US) {
            mark_stopping();
            scan_expired = true;
        }
        stop_expired = s_stopping && now - s_scan_stop_since > SCAN_STOP_WAIT_US;
        if (s_link == Link::Connecting && now - s_connect_since > CONNECT_TIMEOUT_US) {
            s_link = Link::None;
            s_connect_failed = true;
            connect_expired = !s_open_after_scan_stop;
            s_open_after_scan_stop = false;
        } else if (s_open_after_scan_stop && !s_stopping && !s_radio_yield) {
            s_open_after_scan_stop = false;
            open_now = true;
        }
        scan_again = s_scan_requested && !s_scanning && !s_stopping && !s_radio_yield &&
                     !s_open_after_scan_stop && s_link == Link::None && s_stack == Stack::Ready;
        gattc_if = s_gattc_if;
        memcpy(bda, s_peer.bda, sizeof(bda));
    }
    if (scan_expired) {
        request_scan_stop();
    }
    if (stop_expired) {
        ESP_LOGW(TAG, "Extended scan stop timed out");
        finish_scan_stop(false);
    }
    if (open_now) {
        begin_open();
    }
    if (connect_expired) {
        ESP_LOGW(TAG, "Connect timed out");
        cancel_open(bda, gattc_if);
    }
    if (scan_again) {
        // Keep devices already found. Phones often appear only on a later window.
        start_scan(false);
    }
}

Status status()
{
    std::lock_guard<std::mutex> guard(s_lock);
    return {s_stack, s_link, s_enabled, s_scanning, s_connect_failed, s_scan_id, s_count, s_peer};
}

bool getDevice(size_t index, Device &out)
{
    std::lock_guard<std::mutex> guard(s_lock);
    if (index >= s_count) {
        return false;
    }
    out = s_devices[index];
    return true;
}

} // namespace esp_brookesia::apps::ble
