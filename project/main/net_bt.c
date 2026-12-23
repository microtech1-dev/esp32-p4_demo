/*
 * Bluetooth host on the P4. The ESP32-C6-MINI-1 controller is BLE only and
 * speaks HCI over the same SDIO link as Wi-Fi. Bluedroid has no local
 * controller, so HCI is attached through ESP-Hosted before the stack starts.
 */

#include "net_bt.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "board_pins.h"

#include "esp_bluedroid_hci.h"
#include "esp_bt_device.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gattc_api.h"
#include "esp_gatts_api.h"
#include "esp_hosted.h"
#include "esp_hosted_bluedroid.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "net_wifi.h"

#if CONFIG_BT_CLASSIC_ENABLED
#include "esp_gap_bt_api.h"
#endif

static const char *TAG = "net_bt";

static SemaphoreHandle_t s_mux;
static net_bt_dev_t s_devs[NET_BT_MAX];
static int s_count;
static bool s_ready;
static bool s_busy;
static bool s_connected;
static bool s_phone_connected;
static bool s_central_open_pending;
static uint8_t s_central_bda[6];
static volatile bool s_kick;
static volatile bool s_radio_yield;
static bool s_target_found;
#if CONFIG_BT_CLASSIC_ENABLED
static uint8_t s_target_bda[6];
#endif
static esp_gatt_if_t s_gattc_if = ESP_GATT_IF_NONE;
static char s_status[96] = "disabled";
static char s_mac[18] = "--";

#define BOARD_GATTS_APP_ID       0x42
#define BOARD_GATTS_SERVICE_UUID 0xFFF0
#define BOARD_GATTS_CHAR_UUID    0xFFF1
#define BOARD_GATTS_NUM_HANDLES  4
#define BOARD_ADV_HANDLE         0

static uint16_t s_gatts_service_handle;
static uint8_t s_gatts_value[] = "ESP32-P4 ready";
static esp_attr_value_t s_gatts_char_value = {
    .attr_max_len = 64,
    .attr_len = sizeof(s_gatts_value) - 1,
    .attr_value = s_gatts_value,
};
static esp_attr_control_t s_gatts_auto_rsp = {
    .auto_rsp = ESP_GATT_AUTO_RSP,
};

/* Legacy ADV_IND carried through the BLE 5 extended-advertising API. Legacy
 * PDUs keep the board visible to Android/iOS BLE scanner applications. */
static const uint8_t s_adv_data[] = {
    0x02, ESP_BLE_AD_TYPE_FLAG, ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT,
    0x13, ESP_BLE_AD_TYPE_NAME_CMPL,
    'E', 'S', 'P', '3', '2', '-', 'P', '4', '-', 'D', 'E', 'V', '-', 'K', 'I', 'T', '-', 'B',
    0x03, ESP_BLE_AD_TYPE_16SRV_CMPL, 0xF0, 0xFF,
};
static const esp_ble_gap_ext_adv_params_t s_adv_params = {
    .type = ESP_BLE_GAP_SET_EXT_ADV_PROP_LEGACY_IND,
    .interval_min = 0xA0, /* 100 ms */
    .interval_max = 0xF0, /* 150 ms */
    .channel_map = ADV_CHNL_ALL,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
    .tx_power = EXT_ADV_TX_PWR_NO_PREFERENCE,
    .primary_phy = ESP_BLE_GAP_PRI_PHY_1M,
    .max_skip = 0,
    .secondary_phy = ESP_BLE_GAP_PHY_1M,
    .sid = 0,
    .scan_req_notif = false,
};
static const esp_ble_gap_ext_adv_t s_adv_enable = {
    .instance = BOARD_ADV_HANDLE,
    .duration = 0,
    .max_events = 0,
};

static void ble_prefer_coex_interval(const uint8_t *bda);

static void set_status(const char *text)
{
    snprintf(s_status, sizeof(s_status), "%s", text);
}

static void format_addr(char *dst, size_t len, const uint8_t *bda)
{
    snprintf(dst, len, "%02X:%02X:%02X:%02X:%02X:%02X",
             bda[0], bda[1], bda[2], bda[3], bda[4], bda[5]);
}

static bool name_is_target(const char *name)
{
    return name && name[0] && strcasecmp(name, BOARD_BT_TARGET_NAME) == 0;
}

static void ble_connect(const uint8_t *bda, uint8_t addr_type)
{
    if (s_gattc_if == ESP_GATT_IF_NONE) {
        set_status("gatt not ready");
        s_busy = false;
        s_target_found = false;
        return;
    }
    esp_ble_gatt_creat_conn_params_t conn = {0};
    memcpy(conn.remote_bda, bda, 6);
    conn.remote_addr_type = addr_type;
    conn.own_addr_type = BLE_ADDR_TYPE_PUBLIC;
    conn.is_direct = true;
    conn.is_aux = false;
    conn.phy_mask = 0;
    memcpy(s_central_bda, bda, sizeof(s_central_bda));
    s_central_open_pending = true;
    set_status("connecting " BOARD_BT_TARGET_NAME);
    esp_err_t err = esp_ble_gattc_enh_open(s_gattc_if, &conn);
    if (err != ESP_OK) {
        s_central_open_pending = false;
        s_busy = false;
        s_target_found = false;
        set_status("connect failed");
        ESP_LOGW(TAG, "gattc open: %s", esp_err_to_name(err));
    }
}

static void gattc_cb(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if, esp_ble_gattc_cb_param_t *param)
{
    switch (event) {
    case ESP_GATTC_REG_EVT:
        if (param->reg.status == ESP_GATT_OK) {
            s_gattc_if = gattc_if;
            ESP_LOGI(TAG, "GATT client ready");
        } else {
            ESP_LOGW(TAG, "GATT register status %d", param->reg.status);
        }
        break;
    case ESP_GATTC_OPEN_EVT:
        if (!s_central_open_pending ||
            memcmp(param->open.remote_bda, s_central_bda, sizeof(s_central_bda)) != 0) {
            ESP_LOGD(TAG, "Ignore GATTC open event for Peripheral connection");
            break;
        }
        s_central_open_pending = false;
        if (param->open.status == ESP_GATT_OK) {
            s_connected = true;
            s_busy = false;
            ble_prefer_coex_interval(param->open.remote_bda);
            set_status("connected  " BOARD_BT_TARGET_NAME);
            ESP_LOGI(TAG, "BLE connected " BOARD_BT_TARGET_NAME);
        } else {
            s_connected = false;
            s_busy = false;
            s_target_found = false;
            set_status("connect failed");
            ESP_LOGW(TAG, "BLE open status %d", param->open.status);
        }
        break;
    case ESP_GATTC_DISCONNECT_EVT:
        if (!s_connected ||
            memcmp(param->disconnect.remote_bda, s_central_bda, sizeof(s_central_bda)) != 0) {
            break;
        }
        s_connected = false;
        s_busy = false;
        s_target_found = false;
        set_status("disconnected, retry");
        ESP_LOGI(TAG, "BLE Central disconnected");
        break;
    case ESP_GATTC_CLOSE_EVT:
        if (!s_connected ||
            memcmp(param->close.remote_bda, s_central_bda, sizeof(s_central_bda)) != 0) {
            break;
        }
        s_connected = false;
        s_busy = false;
        s_target_found = false;
        set_status("disconnected, retry");
        ESP_LOGI(TAG, "BLE Central closed");
        break;
    default:
        break;
    }
}

static void gatts_cb(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                     esp_ble_gatts_cb_param_t *param)
{
    switch (event) {
    case ESP_GATTS_REG_EVT: {
        if (param->reg.status != ESP_GATT_OK) {
            ESP_LOGE(TAG, "GATT server register status %d", param->reg.status);
            break;
        }
        esp_gatt_srvc_id_t service_id = {
            .is_primary = true,
            .id = {
                .inst_id = 0,
                .uuid = {
                    .len = ESP_UUID_LEN_16,
                    .uuid.uuid16 = BOARD_GATTS_SERVICE_UUID,
                },
            },
        };
        esp_ble_gatts_create_service(gatts_if, &service_id, BOARD_GATTS_NUM_HANDLES);
        break;
    }
    case ESP_GATTS_CREATE_EVT: {
        if (param->create.status != ESP_GATT_OK) {
            ESP_LOGE(TAG, "GATT service create status %d", param->create.status);
            break;
        }
        s_gatts_service_handle = param->create.service_handle;
        esp_ble_gatts_start_service(s_gatts_service_handle);
        esp_bt_uuid_t char_uuid = {
            .len = ESP_UUID_LEN_16,
            .uuid.uuid16 = BOARD_GATTS_CHAR_UUID,
        };
        esp_ble_gatts_add_char(s_gatts_service_handle, &char_uuid,
                               ESP_GATT_PERM_READ_ENCRYPTED |
                                   ESP_GATT_PERM_WRITE_ENCRYPTED,
                               ESP_GATT_CHAR_PROP_BIT_READ | ESP_GATT_CHAR_PROP_BIT_WRITE,
                               &s_gatts_char_value, &s_gatts_auto_rsp);
        break;
    }
    case ESP_GATTS_START_EVT:
        ESP_LOGI(TAG, "Phone GATT service ready, UUID 0x%04X", BOARD_GATTS_SERVICE_UUID);
        break;
    case ESP_GATTS_CONNECT_EVT: {
        char addr[18];
        format_addr(addr, sizeof(addr), param->connect.remote_bda);
        s_phone_connected = true;
        ble_prefer_coex_interval(param->connect.remote_bda);
        set_status("phone connected");
        ESP_LOGI(TAG, "Phone BLE connected: %s", addr);
        esp_err_t err = esp_ble_set_encryption(param->connect.remote_bda,
                                               ESP_BLE_SEC_ENCRYPT_NO_MITM);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Start phone pairing failed: %s", esp_err_to_name(err));
        } else {
            ESP_LOGI(TAG, "Phone pairing/encryption requested (Just Works)");
        }
        break;
    }
    case ESP_GATTS_DISCONNECT_EVT:
        s_phone_connected = false;
        set_status("phone disconnected, advertising");
        ESP_LOGI(TAG, "Phone BLE disconnected, reason=%d", param->disconnect.reason);
        (void)esp_ble_gap_ext_adv_start(1, &s_adv_enable);
        break;
    case ESP_GATTS_WRITE_EVT:
        ESP_LOGI(TAG, "Phone GATT write, len=%u", param->write.len);
        break;
    default:
        break;
    }
}

static void remember(const uint8_t *bda, const char *name, int rssi, bool classic, uint8_t addr_type)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    int slot = -1;
    bool log_update = false;
    for (int i = 0; i < s_count; i++) {
        if (memcmp(s_devs[i].bda, bda, 6) == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (s_count >= NET_BT_MAX) {
            xSemaphoreGive(s_mux);
            return;
        }
        slot = s_count++;
        memset(&s_devs[slot], 0, sizeof(s_devs[slot]));
        memcpy(s_devs[slot].bda, bda, 6);
        format_addr(s_devs[slot].addr, sizeof(s_devs[slot].addr), bda);
        log_update = true;
    }
    if (name && name[0]) {
        if (strcmp(s_devs[slot].name, name) != 0) {
            log_update = true;
        }
        snprintf(s_devs[slot].name, sizeof(s_devs[slot].name), "%s", name);
    } else if (s_devs[slot].name[0] == 0) {
        char addr[18];
        memcpy(addr, s_devs[slot].addr, sizeof(addr));
        snprintf(s_devs[slot].name, sizeof(s_devs[slot].name), "%s", addr);
    }
    s_devs[slot].rssi = rssi;
    s_devs[slot].classic = classic;
    s_devs[slot].addr_type = addr_type;
    net_bt_dev_t found = s_devs[slot];
    xSemaphoreGive(s_mux);
    if (log_update) {
        ESP_LOGI(TAG, "Device found: %s  name %s  rssi %d  %s",
                 found.addr, found.name, found.rssi, found.classic ? "classic" : "BLE");
    }
    if (!classic && name_is_target(found.name) && !s_target_found && !s_connected) {
        s_target_found = true;
        s_busy = true;
        ESP_LOGI(TAG, "Found target %s, address %s", found.name, found.addr);
        (void)esp_ble_gap_stop_ext_scan();
        ble_connect(found.bda, addr_type);
    }
}

#if CONFIG_BT_CLASSIC_ENABLED
static void gap_cb(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_BT_GAP_DISC_RES_EVT: {
        char name[32] = {0};
        int rssi = -129;
        uint32_t cod = 0;
        char bda_str[18];
        snprintf(bda_str, sizeof(bda_str), "%02X:%02X:%02X:%02X:%02X:%02X",
                 param->disc_res.bda[0], param->disc_res.bda[1], param->disc_res.bda[2],
                 param->disc_res.bda[3], param->disc_res.bda[4], param->disc_res.bda[5]);
        ESP_LOGI(TAG, "Device found: %s", bda_str);
        for (int i = 0; i < param->disc_res.num_prop; i++) {
            esp_bt_gap_dev_prop_t *p = &param->disc_res.prop[i];
            if (p->type == ESP_BT_GAP_DEV_PROP_COD && p->val) {
                cod = *(uint32_t *)p->val;
                ESP_LOGI(TAG, "--Class of Device: 0x%" PRIx32, cod);
            } else if (p->type == ESP_BT_GAP_DEV_PROP_BDNAME && p->val) {
                snprintf(name, sizeof(name), "%.*s", (int)p->len, (char *)p->val);
            } else if (p->type == ESP_BT_GAP_DEV_PROP_EIR && p->val) {
                uint8_t len = 0;
                uint8_t *eir = esp_bt_gap_resolve_eir_data(p->val, ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME, &len);
                if (eir == NULL) {
                    eir = esp_bt_gap_resolve_eir_data(p->val, ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME, &len);
                }
                if (eir && len && name[0] == 0) {
                    snprintf(name, sizeof(name), "%.*s", (int)len, (char *)eir);
                }
            } else if (p->type == ESP_BT_GAP_DEV_PROP_RSSI && p->val) {
                rssi = *(int8_t *)p->val;
                ESP_LOGI(TAG, "--RSSI: %d", rssi);
            }
        }
        remember(param->disc_res.bda, name, rssi, true, 0);
        break;
    }
    case ESP_BT_GAP_DISC_STATE_CHANGED_EVT:
        if (param->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STARTED) {
            ESP_LOGI(TAG, "Discovery started.");
        } else if (param->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STOPPED) {
            ESP_LOGI(TAG, "Device discovery stopped.");
            /* bt_discovery: after stop, read remote services of the target. */
            if (s_target_found && !s_busy && !s_connected) {
                s_busy = true;
                set_status("services " BOARD_BT_TARGET_NAME);
                ESP_LOGI(TAG, "Discover services ...");
                if (esp_bt_gap_get_remote_services(s_target_bda) != ESP_OK) {
                    s_busy = false;
                    set_status("connect failed");
                }
            }
        }
        break;
    case ESP_BT_GAP_PIN_REQ_EVT: {
        esp_bt_pin_code_t pin = {'0', '0', '0', '0'};
        esp_bt_gap_pin_reply(param->pin_req.bda, true, 4, pin);
        set_status("pairing pin 0000");
        break;
    }
    case ESP_BT_GAP_CFM_REQ_EVT:
        esp_bt_gap_ssp_confirm_reply(param->cfm_req.bda, true);
        set_status("pairing confirm");
        break;
    case ESP_BT_GAP_ACL_CONN_CMPL_STAT_EVT:
        if (param->acl_conn_cmpl_stat.stat == ESP_BT_STATUS_SUCCESS) {
            s_connected = true;
            set_status("connected  " BOARD_BT_TARGET_NAME);
            ESP_LOGI(TAG, "ACL connected " BOARD_BT_TARGET_NAME);
        }
        break;
    case ESP_BT_GAP_ACL_DISCONN_CMPL_STAT_EVT:
        s_connected = false;
        s_busy = false;
        set_status("disconnected, retry");
        break;
    case ESP_BT_GAP_AUTH_CMPL_EVT:
        if (param->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) {
            s_connected = true;
            set_status("paired  " BOARD_BT_TARGET_NAME);
            ESP_LOGI(TAG, "paired %02X:%02X:%02X:%02X:%02X:%02X",
                     param->auth_cmpl.bda[0], param->auth_cmpl.bda[1], param->auth_cmpl.bda[2],
                     param->auth_cmpl.bda[3], param->auth_cmpl.bda[4], param->auth_cmpl.bda[5]);
        } else {
            set_status("pair failed");
        }
        s_busy = false;
        break;
    case ESP_BT_GAP_RMT_SRVCS_EVT:
        if (param->rmt_srvcs.stat == ESP_BT_STATUS_SUCCESS) {
            s_connected = true;
            set_status("connected  " BOARD_BT_TARGET_NAME);
        } else {
            set_status("connect failed");
        }
        s_busy = false;
        break;
    default:
        break;
    }
}
#endif

static void ble_name(char *dst, size_t dst_len, uint8_t *adv, uint8_t adv_len)
{
    uint8_t nlen = 0;
    uint8_t *nm = esp_ble_resolve_adv_data_by_type(adv, adv_len, ESP_BLE_AD_TYPE_NAME_CMPL, &nlen);
    if (nm == NULL) {
        nm = esp_ble_resolve_adv_data_by_type(adv, adv_len, ESP_BLE_AD_TYPE_NAME_SHORT, &nlen);
    }
    if (nm && nlen) {
        snprintf(dst, dst_len, "%.*s", (int)nlen, (char *)nm);
    }
}

static void ble_cb(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_GAP_BLE_EXT_ADV_SET_PARAMS_COMPLETE_EVT:
        if (param->ext_adv_set_params.status == ESP_BT_STATUS_SUCCESS) {
            (void)esp_ble_gap_config_ext_adv_data_raw(
                BOARD_ADV_HANDLE, sizeof(s_adv_data), s_adv_data);
        } else {
            ESP_LOGE(TAG, "BLE advertising params status %d",
                     param->ext_adv_set_params.status);
        }
        break;
    case ESP_GAP_BLE_EXT_ADV_DATA_SET_COMPLETE_EVT:
        if (param->ext_adv_data_set.status == ESP_BT_STATUS_SUCCESS) {
            (void)esp_ble_gap_ext_adv_start(1, &s_adv_enable);
        } else {
            ESP_LOGE(TAG, "BLE advertising data status %d",
                     param->ext_adv_data_set.status);
        }
        break;
    case ESP_GAP_BLE_EXT_ADV_START_COMPLETE_EVT:
        if (param->ext_adv_start.status == ESP_BT_STATUS_SUCCESS) {
            ESP_LOGI(TAG, "BLE advertising as %s", BOARD_BT_LOCAL_NAME);
        } else {
            ESP_LOGE(TAG, "BLE advertising start status %d",
                     param->ext_adv_start.status);
        }
        break;
    case ESP_GAP_BLE_EXT_SCAN_START_COMPLETE_EVT:
        if (param->ext_scan_start.status != ESP_BT_STATUS_SUCCESS) {
            set_status("ble scan failed");
            ESP_LOGW(TAG, "ble scan start status %d", param->ext_scan_start.status);
        }
        break;
    case ESP_GAP_BLE_EXT_ADV_REPORT_EVT: {
        esp_ble_gap_ext_adv_report_t *r = &param->ext_adv_report.params;
        char name[32] = {0};
        ble_name(name, sizeof(name), r->adv_data, r->adv_data_len);
        remember(r->addr, name[0] ? name : NULL, r->rssi, false, r->addr_type);
        break;
    }
    case ESP_GAP_BLE_SEC_REQ_EVT:
        ESP_LOGI(TAG, "BLE security request accepted");
        esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr, true);
        break;
    case ESP_GAP_BLE_NC_REQ_EVT:
        ESP_LOGI(TAG, "BLE numeric comparison accepted (Just Works)");
        esp_ble_confirm_reply(param->ble_security.key_notif.bd_addr, true);
        break;
    case ESP_GAP_BLE_PASSKEY_REQ_EVT:
        ESP_LOGW(TAG, "Unexpected BLE passkey request with no-input/no-output mode");
        esp_ble_passkey_reply(param->ble_security.ble_req.bd_addr, false, 0);
        break;
    case ESP_GAP_BLE_KEY_EVT:
        ESP_LOGI(TAG, "BLE bonding key stored, type=%u",
                 param->ble_security.ble_key.key_type);
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT: {
        char addr[18];
        format_addr(addr, sizeof(addr), param->ble_security.auth_cmpl.bd_addr);
        if (param->ble_security.auth_cmpl.success) {
            ESP_LOGI(TAG, "BLE pairing complete: %s", addr);
        } else {
            ESP_LOGW(TAG, "BLE pairing failed: %s reason=%u", addr,
                     param->ble_security.auth_cmpl.fail_reason);
        }
        break;
    }
    default:
        break;
    }
}

void net_bt_yield_radio(bool yield)
{
    s_radio_yield = yield;
    if (!s_ready) {
        return;
    }
    if (yield) {
        /* Stop only inquiry. Advertising and an open BLE link stay up;
         * the C6 software coex time-slices them with Wi-Fi. */
        (void)esp_ble_gap_stop_ext_scan();
        ESP_LOGI(TAG, "BLE scan paused for Wi-Fi scan");
    } else if (!s_phone_connected) {
        (void)esp_ble_gap_ext_adv_start(1, &s_adv_enable);
        ESP_LOGI(TAG, "BLE advertising kept with Wi-Fi");
    }
}

static bool wifi_owns_radio(void)
{
    return s_radio_yield || net_wifi_scanning();
}

static void ble_prefer_coex_interval(const uint8_t *bda)
{
    esp_ble_conn_update_params_t params = {0};
    memcpy(params.bda, bda, sizeof(params.bda));
    params.latency = 0;
    params.min_int = 0x18; /* 30 ms */
    params.max_int = 0x28; /* 50 ms */
    params.timeout = 400;  /* 4 s */
    esp_err_t err = esp_ble_gap_update_conn_params(&params);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "BLE conn update: %s", esp_err_to_name(err));
    }
}

static void scan_task(void *arg)
{
    (void)arg;
    /* Give the first Wi-Fi association a short head start, then keep BLE
     * scanning and advertising while the STA stays connected. C6 coex
     * time-slices the shared 2.4 GHz radio. */
    for (int i = 0; i < 12 && !net_wifi_got_ip(); i++) {
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    while (true) {
        if (s_kick) {
            s_kick = false;
            s_busy = false;
            s_connected = false;
            s_target_found = false;
            (void)esp_ble_gap_stop_ext_scan();
        }
        if (!s_ready || s_busy || s_connected || s_phone_connected || wifi_owns_radio()) {
            vTaskDelay(pdMS_TO_TICKS((s_connected || s_phone_connected) ? 8000 : 400));
            continue;
        }
        if (s_gattc_if == ESP_GATT_IF_NONE) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        set_status("scanning " BOARD_BT_TARGET_NAME);
        ESP_LOGI(TAG, "BT local name %s, MAC %s", BOARD_BT_LOCAL_NAME, s_mac);
        s_target_found = false;
        /* C6 controller is BLE only. One period, then yield the radio. */
        esp_err_t err = esp_ble_gap_start_ext_scan(200, 2);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "ble scan: %s", esp_err_to_name(err));
        } else {
            for (int t = 0; t < 14 && !wifi_owns_radio(); t++) {
                vTaskDelay(pdMS_TO_TICKS(200));
            }
            esp_ble_gap_stop_ext_scan();
        }
        if (!s_busy && !s_connected) {
            char line[96];
            snprintf(line, sizeof(line), "searching %s", BOARD_BT_TARGET_NAME);
            set_status(line);
        }
        ESP_LOGI(TAG, "scan pass, devices=%d target=%s", s_count, BOARD_BT_TARGET_NAME);
        xSemaphoreTake(s_mux, portMAX_DELAY);
        for (int i = 0; i < s_count; i++) {
            ESP_LOGI(TAG, "  [%d] %s  %s  rssi=%d  %s",
                     i, s_devs[i].name, s_devs[i].addr, s_devs[i].rssi,
                     s_devs[i].classic ? "classic" : "BLE");
        }
        xSemaphoreGive(s_mux);
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}

static esp_err_t configure_ble_security(void)
{
    esp_ble_auth_req_t auth_req = ESP_LE_AUTH_BOND;
    esp_ble_io_cap_t io_cap = ESP_IO_CAP_NONE;
    uint8_t key_size = 16;
    uint8_t init_key = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    uint8_t rsp_key = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    uint8_t accept_specified_auth = ESP_BLE_ONLY_ACCEPT_SPECIFIED_AUTH_DISABLE;
    uint8_t oob_support = ESP_BLE_OOB_DISABLE;

    esp_err_t err = esp_ble_gap_set_security_param(
        ESP_BLE_SM_AUTHEN_REQ_MODE, &auth_req, sizeof(auth_req));
    if (err == ESP_OK) {
        err = esp_ble_gap_set_security_param(
            ESP_BLE_SM_IOCAP_MODE, &io_cap, sizeof(io_cap));
    }
    if (err == ESP_OK) {
        err = esp_ble_gap_set_security_param(
            ESP_BLE_SM_MAX_KEY_SIZE, &key_size, sizeof(key_size));
    }
    if (err == ESP_OK) {
        err = esp_ble_gap_set_security_param(
            ESP_BLE_SM_ONLY_ACCEPT_SPECIFIED_SEC_AUTH,
            &accept_specified_auth, sizeof(accept_specified_auth));
    }
    if (err == ESP_OK) {
        err = esp_ble_gap_set_security_param(
            ESP_BLE_SM_OOB_SUPPORT, &oob_support, sizeof(oob_support));
    }
    if (err == ESP_OK) {
        err = esp_ble_gap_set_security_param(
            ESP_BLE_SM_SET_INIT_KEY, &init_key, sizeof(init_key));
    }
    if (err == ESP_OK) {
        err = esp_ble_gap_set_security_param(
            ESP_BLE_SM_SET_RSP_KEY, &rsp_key, sizeof(rsp_key));
    }
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "BLE security: Just Works + bonding, key size 16");
    }
    return err;
}

esp_err_t net_bt_init(void)
{
#if !BOARD_ENABLE_BT
    set_status("disabled");
    ESP_LOGI(TAG, "bluetooth disabled");
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (s_ready) {
        return ESP_OK;
    }
    if (s_mux == NULL) {
        s_mux = xSemaphoreCreateMutex();
        if (s_mux == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (!net_wifi_ready()) {
        set_status("waiting C6");
        ESP_LOGW(TAG, "C6 Hosted not up, BT scan skipped");
        ESP_LOGW(TAG, "BT MAC --");
        return ESP_ERR_INVALID_STATE;
    }
    /* Same ESP32-C6-MINI-1 as Wi-Fi. P4 has no BT controller, so HCI
     * goes over that SDIO link. The local VHCI register fails unless the
     * Hosted driver is attached first. */
    ESP_LOGI(TAG, "BT on ESP32-C6-MINI-1 (SDIO shared with Wi-Fi)");
    esp_err_t rpc = esp_hosted_bt_controller_init();
    if (rpc != ESP_OK) {
        set_status("C6 controller init failed");
        ESP_LOGE(TAG, "C6 BT controller init: %s", esp_err_to_name(rpc));
        return rpc;
    }
    rpc = esp_hosted_bt_controller_enable();
    if (rpc != ESP_OK) {
        set_status("C6 controller enable failed");
        ESP_LOGE(TAG, "C6 BT controller enable: %s", esp_err_to_name(rpc));
        return rpc;
    }
    hosted_hci_bluedroid_open();
    esp_bluedroid_hci_driver_operations_t operations = {
        .send = hosted_hci_bluedroid_send,
        .check_send_available = hosted_hci_bluedroid_check_send_available,
        .register_host_callback = hosted_hci_bluedroid_register_host_callback,
    };
    esp_err_t err = esp_bluedroid_attach_hci_driver(&operations);
    if (err != ESP_OK) {
        set_status("hci attach failed");
        ESP_LOGE(TAG, "hci attach: %s", esp_err_to_name(err));
        return err;
    }
    esp_bluedroid_config_t bluedroid_cfg = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    err = esp_bluedroid_init_with_cfg(&bluedroid_cfg);
    if (err != ESP_OK) {
        set_status("bt init failed");
        ESP_LOGE(TAG, "bluedroid init: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_bluedroid_enable();
    if (err != ESP_OK) {
        set_status("bt enable failed");
        ESP_LOGE(TAG, "bluedroid enable: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_ble_gap_set_device_name(BOARD_BT_LOCAL_NAME);
    if (err != ESP_OK) {
        /* Do not prevent Central scanning if advertising setup later fails. */
        ESP_LOGW(TAG, "set local name: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "BT local name: %s", BOARD_BT_LOCAL_NAME);
    }
#if CONFIG_BT_CLASSIC_ENABLED
    err = esp_bt_gap_register_callback(gap_cb);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gap cb: %s", esp_err_to_name(err));
        return err;
    }
#endif
    err = esp_ble_gap_register_callback(ble_cb);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ble gap cb: %s", esp_err_to_name(err));
        return err;
    }
    err = configure_ble_security();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "BLE security config: %s", esp_err_to_name(err));
        return err;
    }
    esp_ble_ext_scan_params_t ext = {
        .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
        .filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
        /* Keep scan responses: many BLE devices put their name there. */
        /* Reset the duplicate cache each scan period. Reporting every
         * advertisement floods the SDIO link shared with Wi-Fi. */
        .scan_duplicate = BLE_SCAN_DUPLICATE_ENABLE_RESET,
        .cfg_mask = ESP_BLE_GAP_EXT_SCAN_CFG_UNCODE_MASK,
        .uncoded_cfg = {
            .scan_type = BLE_SCAN_TYPE_ACTIVE,
            /* 160 ms interval, 30 ms window: about 20% airtime, so the
             * C6 software coex can still dwell on Wi-Fi channels. */
            .scan_interval = 0x100,
            .scan_window = 0x30,
        },
    };
    esp_err_t scan_err = esp_ble_gap_set_ext_scan_params(&ext);
    if (scan_err != ESP_OK) {
        ESP_LOGW(TAG, "ble scan params: %s", esp_err_to_name(scan_err));
    }
    err = esp_ble_gattc_register_callback(gattc_cb);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gattc cb: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_ble_gattc_app_register(0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gattc app: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_ble_gatts_register_callback(gatts_cb);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gatts cb: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_ble_gatts_app_register(BOARD_GATTS_APP_ID);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gatts app: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_ble_gap_ext_adv_set_params(BOARD_ADV_HANDLE, &s_adv_params);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "advertising params: %s", esp_err_to_name(err));
    }
    s_ready = true;
    set_status("advertising + scanning");
    if (xTaskCreatePinnedToCore(scan_task, "bt_scan", 4096, NULL, 3, NULL, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    const uint8_t *mac = esp_bt_dev_get_address();
    if (mac) {
        snprintf(s_mac, sizeof(s_mac), "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        ESP_LOGI(TAG, "BT MAC %s", s_mac);
    } else {
        ESP_LOGW(TAG, "BT MAC unavailable");
    }
    return ESP_OK;
#endif
}

int net_bt_copy(net_bt_dev_t *out, int max)
{
    if (s_mux == NULL) {
        return 0;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    int n = s_count < max ? s_count : max;
    if (n > 0) {
        memcpy(out, s_devs, (size_t)n * sizeof(s_devs[0]));
    }
    xSemaphoreGive(s_mux);
    return n;
}

esp_err_t net_bt_pair(int index)
{
#if !BOARD_ENABLE_BT
    (void)index;
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (!s_ready || s_mux == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    net_bt_dev_t dev;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (index < 0 || index >= s_count) {
        xSemaphoreGive(s_mux);
        return ESP_ERR_INVALID_ARG;
    }
    dev = s_devs[index];
    xSemaphoreGive(s_mux);
    s_busy = true;
    s_target_found = true;
    char line[96];
    snprintf(line, sizeof(line), "connecting %s", dev.name);
    set_status(line);
    (void)esp_ble_gap_stop_ext_scan();
    ble_connect(dev.bda, dev.addr_type);
    return ESP_OK;
#endif
}

esp_err_t net_bt_test(void)
{
#if !BOARD_ENABLE_BT
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (!s_ready) {
        set_status("bt not ready");
        return ESP_ERR_INVALID_STATE;
    }
    s_kick = true;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_count = 0;
    memset(s_devs, 0, sizeof(s_devs));
    xSemaphoreGive(s_mux);
    set_status("test " BOARD_BT_TARGET_NAME);
    ESP_LOGI(TAG, "test scan/pair %s", BOARD_BT_TARGET_NAME);
    (void)esp_ble_gap_stop_ext_scan();
    return ESP_OK;
#endif
}

void net_bt_status(char *buf, size_t len)
{
    snprintf(buf, len, "%s", s_status);
}

void net_bt_get_name(char *buf, size_t len)
{
    snprintf(buf, len, "%s", BOARD_BT_LOCAL_NAME);
}

void net_bt_get_mac(char *buf, size_t len)
{
    snprintf(buf, len, "%s", s_mac);
}

bool net_bt_ready(void)
{
    return s_ready;
}

bool net_bt_connected(void)
{
    return s_connected || s_phone_connected;
}
