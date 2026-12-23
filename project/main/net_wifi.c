/*
 * Wi-Fi station through the ESP32-C6 (esp_wifi_remote / esp_hosted).
 * Connects to the fixed SSID in board_pins.h and retries on drop.
 */

#include "net_wifi.h"

#include <stdio.h>
#include <string.h>

#include "board_pins.h"
#include "net_bt.h"
#include "driver/sdmmc_host.h"
#include "sdkconfig.h"

#include "esp_event.h"
#include "esp_hosted.h"
#include "esp_hosted_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "net_wifi";

#define WIFI_STARTED_BIT      BIT0
#define WIFI_CONNECTED_BIT    BIT1
#define WIFI_FAIL_BIT         BIT2
#define WIFI_DISCONNECTED_BIT BIT3
#define WIFI_MAX_RETRY        10

/* Channels 1-13. Bit 0 is the 2.4 GHz bypass flag and must stay clear. */
#define WIFI_SCAN_CH_1_13     0x3FFE

static SemaphoreHandle_t s_mux;
static EventGroupHandle_t s_eg;
static esp_netif_t *s_ap_netif;
static net_wifi_ap_t s_aps[NET_WIFI_MAX];
static int s_count;
static bool s_ready;
static bool s_hw_inited;
static bool s_task_started;
static bool s_event_reg;
static bool s_connecting;
static bool s_scanning;
static bool s_got_ip;
static volatile bool s_rescan;
static int s_retry_num;
static volatile bool s_transport_up;
static volatile bool s_hosted_busy;
static char s_status[96] = "disabled";
static char s_ip[16] = "0.0.0.0";
static char s_mac[18] = "--";

static void set_status(const char *text)
{
    snprintf(s_status, sizeof(s_status), "%s", text);
}

static void log_wifi_mac(void)
{
    uint8_t mac[6] = {0};
    esp_err_t err = esp_wifi_get_mac(WIFI_IF_STA, mac);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "WiFi MAC unavailable: %s", esp_err_to_name(err));
        return;
    }
    snprintf(s_mac, sizeof(s_mac), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    ESP_LOGI(TAG, "WiFi MAC %s", s_mac);
}

static void hosted_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    if (id == ESP_HOSTED_EVENT_TRANSPORT_UP || id == ESP_HOSTED_EVENT_CP_INIT) {
        s_transport_up = true;
        ESP_LOGI(TAG, "C6 Hosted event %d", (int)id);
    } else if (id == ESP_HOSTED_EVENT_TRANSPORT_DOWN ||
               id == ESP_HOSTED_EVENT_TRANSPORT_FAILURE) {
        s_transport_up = false;
        ESP_LOGW(TAG, "C6 Hosted down event %d", (int)id);
    }
}

/* SDMMC turns the card clock off between commands, so a scope on SD2_CLK
 * (GPIO18) sees a flat line after enumeration. Keep that pin toggling. */
static void sd2_clk_hold(bool program_freq)
{
    const int slot = CONFIG_ESP_HOSTED_SDIO_SLOT;
    esp_err_t err = ESP_OK;
    if (program_freq) {
        err = sdmmc_host_set_card_clk(slot, CONFIG_ESP_HOSTED_SDIO_CLOCK_FREQ_KHZ);
    }
    if (err == ESP_OK) {
        err = sdmmc_host_set_cclk_always_on(slot, true);
    }
    int real_khz = 0;
    if (err == ESP_OK) {
        (void)sdmmc_host_get_real_freq(slot, &real_khz);
        ESP_LOGI(TAG, "SD2_CLK GPIO%d running, set %d kHz, real %d kHz",
                 CONFIG_ESP_HOSTED_SDIO_PIN_CLK, CONFIG_ESP_HOSTED_SDIO_CLOCK_FREQ_KHZ, real_khz);
    } else {
        ESP_LOGW(TAG, "SD2_CLK GPIO%d hold failed: %s",
                 CONFIG_ESP_HOSTED_SDIO_PIN_CLK, esp_err_to_name(err));
    }
}

static esp_err_t wait_hosted(void)
{
    if (s_transport_up) {
        sd2_clk_hold(false);
        return ESP_OK;
    }
    s_hosted_busy = true;
    set_status("waiting C6");
    ESP_LOGI(TAG, "ESP32-C6-MINI-1 WiFi+BT SDIO4 CLK%d CMD%d D0-D3 %d %d %d %d CHIP_PU%d active-high %d kHz",
             CONFIG_ESP_HOSTED_SDIO_PIN_CLK, CONFIG_ESP_HOSTED_SDIO_PIN_CMD,
             CONFIG_ESP_HOSTED_SDIO_PIN_D0, CONFIG_ESP_HOSTED_SDIO_PIN_D1,
             CONFIG_ESP_HOSTED_SDIO_PIN_D2, CONFIG_ESP_HOSTED_SDIO_PIN_D3,
             CONFIG_ESP_HOSTED_SDIO_GPIO_RESET_SLAVE, CONFIG_ESP_HOSTED_SDIO_CLOCK_FREQ_KHZ);

    if (!s_event_reg) {
        esp_err_t err = esp_event_handler_register(ESP_HOSTED_EVENT, ESP_EVENT_ANY_ID,
                                                   hosted_event, NULL);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "hosted event: %s", esp_err_to_name(err));
        } else {
            s_event_reg = true;
        }
    }

    /* Do not start SD2_CLK here. Forcing 10 MHz before CHIP_PU reset made
     * enumeration skip the 400 kHz probe; function 1 ready (CCCR 0x03)
     * stayed clear and CMD52 timed out (0x107). The slot's own first
     * command uses 400 kHz. Hold the pin only after the link is up. */
    /* connect_to_slave() blocks through reset + card init and still
     * returns OK when reconfigure fails. Retry the reset twice. */
    for (int attempt = 0; attempt < 2 && !s_transport_up; attempt++) {
        (void)esp_hosted_connect_to_slave();
        for (int i = 0; i < 15 && !s_transport_up; i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    /* Last command gates SD2_CLK again. Leave GPIO18 toggling either way. */
    sd2_clk_hold(false);
    s_hosted_busy = false;
    if (!s_transport_up) {
        set_status("C6 Hosted down");
        ESP_LOGE(TAG, "no ESP_HOSTED_EVENT_TRANSPORT_UP");
        ESP_LOGE(TAG, "C6 SDIO CLK is running; FN1 I/O Ready never set. "
                 "Flash ESP-Hosted slave firmware to the C6 (not this P4 image)");
        ESP_LOGW(TAG, "WiFi MAC --");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "C6 Hosted transport up");
    return ESP_OK;
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        xEventGroupSetBits(s_eg, WIFI_STARTED_BIT);
        ESP_LOGI(TAG, "sta started");
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *ev = data;
        s_connecting = false;
        s_got_ip = false;
        ESP_LOGW(TAG, "sta disconnected, reason=%d rssi=%d",
                 ev ? ev->reason : -1, ev ? ev->rssi : 0);
        snprintf(s_ip, sizeof(s_ip), "0.0.0.0");
        /* examples/wifi/getting_started/station: retry, then FAIL. */
        xEventGroupSetBits(s_eg, WIFI_DISCONNECTED_BIT);
        if (s_scanning) {
            ESP_LOGI(TAG, "disconnect during scan, reason=%d", ev ? ev->reason : -1);
            return;
        }
        if (s_retry_num < WIFI_MAX_RETRY) {
            s_connecting = true;
            esp_wifi_connect();
            s_retry_num++;
            set_status("retry " BOARD_WIFI_SSID);
            ESP_LOGI(TAG, "retry to connect to the AP");
        } else {
            xEventGroupSetBits(s_eg, WIFI_FAIL_BIT);
            set_status("connect fail");
            ESP_LOGI(TAG, "connect to the AP fail");
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&ev->ip_info.ip));
        s_connecting = false;
        s_got_ip = true;
        s_retry_num = 0;
        /* Modem sleep gives the C6 coex scheduler idle slots for BLE
         * while the STA stays associated. */
        (void)esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
        xEventGroupSetBits(s_eg, WIFI_CONNECTED_BIT);
        char line[96];
        snprintf(line, sizeof(line), "connected  %s", s_ip);
        set_status(line);
        ESP_LOGI(TAG, "got ip:" IPSTR, IP2STR(&ev->ip_info.ip));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_START) {
        ESP_LOGI(TAG, "SoftAP ready: %s", BOARD_WIFI_AP_SSID);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *ev = data;
        ESP_LOGI(TAG, "SoftAP phone joined " MACSTR ", aid=%d",
                 MAC2STR(ev->mac), ev->aid);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *ev = data;
        ESP_LOGI(TAG, "SoftAP client left " MACSTR ", aid=%d",
                 MAC2STR(ev->mac), ev->aid);
    }
}

/* Full-channel active scan. BLE scan/adv must already be paused: the C6
 * has one 2.4 GHz radio, and a short coex slice cannot finish a probe. */
static esp_err_t wifi_scan_once(uint16_t *ap_count, wifi_ap_record_t *ap_info, uint16_t *stored)
{
    wifi_scan_config_t scan_cfg = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = true,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time.active.min = 100,
        .scan_time.active.max = 220,
        .scan_time.passive = 220,
        .home_chan_dwell_time = 30,
        .channel_bitmap.ghz_2_channels = WIFI_SCAN_CH_1_13,
        .channel_bitmap.ghz_5_channels = 0x1, /* C6 is 2.4 GHz only */
        .coex_background_scan = true,
    };
    *ap_count = 0;
    *stored = 0;
    esp_err_t err = esp_wifi_scan_start(&scan_cfg, true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_scan_start: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_wifi_scan_get_ap_num(ap_count);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan get ap num: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "Total APs scanned = %u", *ap_count);
    if (*ap_count == 0) {
        return ESP_OK;
    }
    *stored = NET_WIFI_MAX;
    err = esp_wifi_scan_get_ap_records(stored, ap_info);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan get records: %s", esp_err_to_name(err));
        *stored = 0;
        return err;
    }
    return ESP_OK;
}

static esp_err_t wifi_scan_blocking(void)
{
    uint16_t number = 0;
    wifi_ap_record_t ap_info[NET_WIFI_MAX];
    uint16_t ap_count = 0;

    memset(ap_info, 0, sizeof(ap_info));
    s_scanning = true;
    /* Pause only the BLE scan window. Advertising and an existing BLE
     * link stay up so Wi-Fi and Bluetooth can remain connected together. */
    net_bt_yield_radio(true);
    set_status("scanning APs");
    log_wifi_mac();
    /* A connect attempt can reject scan_start. Drop only a half-open
     * association; an STA that already has an IP stays connected. */
    if (!s_got_ip) {
        xEventGroupClearBits(s_eg, WIFI_DISCONNECTED_BIT);
        if (esp_wifi_disconnect() == ESP_OK) {
            (void)xEventGroupWaitBits(s_eg, WIFI_DISCONNECTED_BIT, pdTRUE, pdTRUE, pdMS_TO_TICKS(800));
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGI(TAG, "scan start ch 1-13, BLE scan paused");
    esp_err_t err = wifi_scan_once(&ap_count, ap_info, &number);
    if (err == ESP_OK && ap_count == 0) {
        ESP_LOGW(TAG, "no AP on first pass, scan again");
        vTaskDelay(pdMS_TO_TICKS(200));
        err = wifi_scan_once(&ap_count, ap_info, &number);
    }
    s_scanning = false;
    net_bt_yield_radio(false);
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "scan done, reported = %u, stored = %u", ap_count, number);
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_count = (int)number;
    for (int i = 0; i < s_count; i++) {
        if (ap_info[i].ssid[0]) {
            snprintf(s_aps[i].ssid, sizeof(s_aps[i].ssid), "%s", (char *)ap_info[i].ssid);
        } else {
            snprintf(s_aps[i].ssid, sizeof(s_aps[i].ssid), "(hidden)");
        }
        s_aps[i].rssi = ap_info[i].rssi;
        s_aps[i].channel = ap_info[i].primary;
        s_aps[i].secure = ap_info[i].authmode != WIFI_AUTH_OPEN;
        ESP_LOGI(TAG, "SSID \t\t%s", s_aps[i].ssid);
        ESP_LOGI(TAG, "RSSI \t\t%d", s_aps[i].rssi);
        ESP_LOGI(TAG, "Channel \t\t%d", s_aps[i].channel);
    }
    xSemaphoreGive(s_mux);
    return ESP_OK;
}

static void connect_task(void *arg)
{
    (void)arg;
    EventBits_t bits = xEventGroupWaitBits(s_eg, WIFI_STARTED_BIT, pdFALSE, pdTRUE, pdMS_TO_TICKS(20000));
    if ((bits & WIFI_STARTED_BIT) == 0) {
        set_status("sta not started");
        ESP_LOGW(TAG, "STA_START did not arrive");
        vTaskDelete(NULL);
        return;
    }
    /* Association uses an all-channel scan while BLE is paused. The UI
     * test button still runs an explicit AP list scan. */
    s_retry_num = 0;
    (void)net_wifi_connect(BOARD_WIFI_SSID, BOARD_WIFI_PASS);
    while (true) {
        if (s_rescan && !s_scanning) {
            s_rescan = false;
            (void)wifi_scan_blocking();
            s_retry_num = 0;
            xEventGroupClearBits(s_eg, WIFI_FAIL_BIT | WIFI_CONNECTED_BIT);
            (void)net_wifi_connect(BOARD_WIFI_SSID, BOARD_WIFI_PASS);
        }
        bits = xEventGroupWaitBits(s_eg, WIFI_FAIL_BIT, pdTRUE, pdFALSE, pdMS_TO_TICKS(1000));
        if (bits & WIFI_FAIL_BIT) {
            ESP_LOGI(TAG, "Failed to connect to SSID:%s", BOARD_WIFI_SSID);
            vTaskDelay(pdMS_TO_TICKS(3000));
            s_retry_num = 0;
            (void)net_wifi_connect(BOARD_WIFI_SSID, BOARD_WIFI_PASS);
        }
    }
}

esp_err_t net_wifi_init(void)
{
#if !BOARD_ENABLE_WIFI
    set_status("disabled");
    ESP_LOGI(TAG, "wifi disabled");
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (s_ready) {
        return ESP_OK;
    }
    if (s_mux == NULL) {
        s_mux = xSemaphoreCreateMutex();
        s_eg = xEventGroupCreate();
        if (s_mux == NULL || s_eg == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (wait_hosted() != ESP_OK) {
        return ESP_FAIL;
    }

    if (!s_hw_inited) {
        if (esp_netif_get_handle_from_ifkey("WIFI_STA_DEF") == NULL) {
            esp_netif_create_default_wifi_sta();
        }
        s_ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
        if (s_ap_netif == NULL) {
            s_ap_netif = esp_netif_create_default_wifi_ap();
        }
        if (s_ap_netif == NULL) {
            set_status("SoftAP netif failed");
            return ESP_FAIL;
        }
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        esp_err_t err = esp_wifi_init(&cfg);
        if (err != ESP_OK) {
            set_status("wifi init failed");
            ESP_LOGE(TAG, "esp_wifi_init: %s", esp_err_to_name(err));
            return err;
        }
        ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
        ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL));
        ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
        /* Station connects upstream; SoftAP makes the board discoverable to
         * phones at 192.168.4.1. Both roles run on the C6 radio. */
        wifi_config_t wifi_config = {0};
        snprintf((char *)wifi_config.sta.ssid, sizeof(wifi_config.sta.ssid), "%s", BOARD_WIFI_SSID);
        snprintf((char *)wifi_config.sta.password, sizeof(wifi_config.sta.password), "%s", BOARD_WIFI_PASS);
        wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
        wifi_config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
        wifi_config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
        wifi_config_t ap_config = {0};
        snprintf((char *)ap_config.ap.ssid, sizeof(ap_config.ap.ssid), "%s", BOARD_WIFI_AP_SSID);
        snprintf((char *)ap_config.ap.password, sizeof(ap_config.ap.password), "%s", BOARD_WIFI_AP_PASS);
        ap_config.ap.ssid_len = strlen(BOARD_WIFI_AP_SSID);
        ap_config.ap.channel = 1;
        ap_config.ap.max_connection = 4;
        ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ap_config.ap.pmf_cfg.capable = true;
        ap_config.ap.pmf_cfg.required = false;
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
        wifi_country_t country = {
            .cc = "CN",
            .schan = 1,
            .nchan = 13,
            .policy = WIFI_COUNTRY_POLICY_MANUAL,
        };
        ESP_ERROR_CHECK(esp_wifi_set_country(&country));
        ESP_ERROR_CHECK(esp_wifi_start());
        ESP_ERROR_CHECK(esp_wifi_set_protocol(WIFI_IF_STA,
            WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_11AX));
        ESP_ERROR_CHECK(esp_wifi_set_protocol(WIFI_IF_AP,
            WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_11AX));
        /* PS none during the first association; GOT_IP switches to modem sleep. */
        esp_wifi_set_ps(WIFI_PS_NONE);
        wifi_country_t applied = {0};
        if (esp_wifi_get_country(&applied) == ESP_OK) {
            ESP_LOGI(TAG, "country %.2s schan=%u nchan=%u",
                     applied.cc, applied.schan, applied.nchan);
        }
        log_wifi_mac();
        s_hw_inited = true;
    }

    s_ready = true;
    set_status("connecting " BOARD_WIFI_SSID);
    if (!s_task_started) {
        if (xTaskCreatePinnedToCore(connect_task, "wifi_sta", 6144, NULL, 3, NULL, 0) != pdPASS) {
            s_ready = false;
            return ESP_ERR_NO_MEM;
        }
        s_task_started = true;
    }
    ESP_LOGI(TAG, "sta ready, auto-connect %s", BOARD_WIFI_SSID);
    ESP_LOGI(TAG, "SoftAP SSID=%s address=192.168.4.1", BOARD_WIFI_AP_SSID);
    return ESP_OK;
#endif
}

int net_wifi_copy(net_wifi_ap_t *out, int max)
{
    if (s_mux == NULL) {
        return 0;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    int n = s_count < max ? s_count : max;
    if (n > 0) {
        memcpy(out, s_aps, (size_t)n * sizeof(s_aps[0]));
    }
    xSemaphoreGive(s_mux);
    return n;
}

esp_err_t net_wifi_connect(const char *ssid, const char *password)
{
#if !BOARD_ENABLE_WIFI
    (void)ssid;
    (void)password;
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (!s_ready || ssid == NULL || ssid[0] == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    wifi_config_t cfg = {0};
    snprintf((char *)cfg.sta.ssid, sizeof(cfg.sta.ssid), "%s", ssid);
    if (password) {
        snprintf((char *)cfg.sta.password, sizeof(cfg.sta.password), "%s", password);
    }
    cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    cfg.sta.pmf_cfg.capable = true;
    cfg.sta.pmf_cfg.required = false;
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err != ESP_OK) {
        set_status("config failed");
        return err;
    }
    s_connecting = true;
    char line[96];
    snprintf(line, sizeof(line), "connecting %s", ssid);
    set_status(line);
    ESP_LOGI(TAG, "connect ssid=%s", ssid);
    err = esp_wifi_connect();
    if (err != ESP_OK) {
        s_connecting = false;
        set_status("connect failed");
        ESP_LOGW(TAG, "esp_wifi_connect: %s", esp_err_to_name(err));
    }
    return err;
#endif
}

esp_err_t net_wifi_scan(void)
{
#if !BOARD_ENABLE_WIFI
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (!s_ready || s_scanning) {
        return ESP_ERR_INVALID_STATE;
    }
    s_rescan = true;
    set_status("scanning APs");
    return ESP_OK;
#endif
}

esp_err_t net_wifi_test(void)
{
#if !BOARD_ENABLE_WIFI
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (!s_ready) {
        set_status("wifi not ready");
        return ESP_ERR_INVALID_STATE;
    }
    s_got_ip = false;
    s_connecting = false;
    snprintf(s_ip, sizeof(s_ip), "0.0.0.0");
    set_status("test scan " BOARD_WIFI_SSID);
    ESP_LOGI(TAG, "test scan+connect %s", BOARD_WIFI_SSID);
    return net_wifi_scan();
#endif
}

void net_wifi_status(char *buf, size_t len)
{
    snprintf(buf, len, "%s", s_status);
}

void net_wifi_get_ip(char *buf, size_t len)
{
    snprintf(buf, len, "%s", s_ip);
}

void net_wifi_get_mac(char *buf, size_t len)
{
    snprintf(buf, len, "%s", s_mac);
}

void net_wifi_get_ap_ip(char *buf, size_t len)
{
    esp_netif_ip_info_t info = {0};
    if (s_ap_netif != NULL && esp_netif_get_ip_info(s_ap_netif, &info) == ESP_OK) {
        snprintf(buf, len, IPSTR, IP2STR(&info.ip));
    } else {
        snprintf(buf, len, "0.0.0.0");
    }
}

bool net_wifi_ready(void)
{
    return s_ready;
}

bool net_wifi_got_ip(void)
{
    return s_got_ip;
}

bool net_wifi_hosted_busy(void)
{
    return s_hosted_busy;
}

bool net_wifi_scanning(void)
{
    return s_scanning;
}

bool net_wifi_connecting(void)
{
    return s_connecting;
}
