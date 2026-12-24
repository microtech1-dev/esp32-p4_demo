/*
 * SPDX-FileCopyrightText: 2023-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "Settings.hpp"
#include "lvgl.h"
#include "esp_brookesia.hpp"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "NetEth.h"
#include "ui/BleCentral.hpp"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <atomic>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#ifdef ESP_UTILS_LOG_TAG
#undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "BS:Settings"
#include "esp_lib_utils.h"

#define I2C_MASTER_FREQ_HZ 100000
#define I2C_MASTER_TIMEOUT_MS 1000
// Settings page icons.
LV_IMG_DECLARE(WIFI);
LV_IMG_DECLARE(sound);
LV_IMG_DECLARE(info);
LV_IMG_DECLARE(BLE);
LV_IMG_DECLARE(backlights);
LV_IMG_DECLARE(arrow);
LV_IMG_DECLARE(img_app_settings);

namespace esp_brookesia::apps
{
    static constexpr int SETTINGS_PAGE_MARGIN = 40;
    static constexpr int SETTINGS_LIST_WIDTH = BSP_LCD_H_RES - SETTINGS_PAGE_MARGIN * 2;
    static constexpr int SETTINGS_LIST_HEIGHT = BSP_LCD_V_RES - 220;
    static constexpr int SETTINGS_ROW_HEIGHT = 88;
    static bool s_time_sync_started = false;
    static bool s_time_synced = false;
    static std::atomic<bool> s_wifi_connected{false};

    static void apply_china_timezone()
    {
        setenv("TZ", "CST-8", 1);
        tzset();
    }

    static void time_sync_notification_cb(struct timeval *tv)
    {
        (void)tv;
        apply_china_timezone();
        s_time_synced = true;
        time_t now = time(nullptr);
        struct tm timeinfo = {};
        localtime_r(&now, &timeinfo);
        ESP_UTILS_LOGI(
            "SNTP time synced: %04d-%02d-%02d %02d:%02d:%02d CST-8",
            timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday,
            timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
    }

    static void start_time_sync_once()
    {
        if (s_time_sync_started || esp_sntp_enabled()) {
            return;
        }

        // Started after Wi-Fi or Ethernet has an address, so SNTP is not retried
        // before the network stack can resolve a server.
        apply_china_timezone();
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "ntp.aliyun.com");
        esp_sntp_setservername(1, "cn.pool.ntp.org");
        esp_sntp_setservername(2, "pool.ntp.org");
        esp_sntp_set_time_sync_notification_cb(time_sync_notification_cb);
        esp_sntp_init();
        s_time_sync_started = true;
        ESP_UTILS_LOGI("SNTP time sync started");
    }

    namespace
    {
        static esp_netif_t *wifi_sta_netif_lookup(void)
        {
            esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            if (netif != nullptr) {
                return netif;
            }
            for (netif = esp_netif_next_unsafe(nullptr); netif != nullptr; netif = esp_netif_next_unsafe(netif)) {
                const char *ifkey = esp_netif_get_ifkey(netif);
                if (ifkey != nullptr && strcmp(ifkey, "WIFI_STA_DEF") == 0) {
                    return netif;
                }
            }
            return nullptr;
        }
    } // namespace

    bool Settings::waitForEsp32c6Coprocessor(uint32_t timeout_ms)
    {
        const uint32_t step_ms = 200;
        for (uint32_t waited = 0; waited < timeout_ms; waited += step_ms) {
            uint8_t mac[6] = {};
            if (esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK) {
                ESP_UTILS_LOGI(
                    "C6 Wi-Fi ready, MAC %02X:%02X:%02X:%02X:%02X:%02X",
                    mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
                return true;
            }
            vTaskDelay(pdMS_TO_TICKS(step_ms));
        }
        ESP_UTILS_LOGW("ESP32-C6 coprocessor not ready after %u ms", (unsigned)timeout_ms);
        return false;
    }

    static void network_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
    {
        (void)arg;
        (void)event_data;

        if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
            s_wifi_connected = true;
            start_time_sync_once();
        } else if (event_base == IP_EVENT && event_id == IP_EVENT_ETH_GOT_IP) {
            start_time_sync_once();
        } else if ((event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) ||
                   (event_base == IP_EVENT && event_id == IP_EVENT_STA_LOST_IP)) {
            s_wifi_connected = false;
        }
    }

    Settings *Settings::_instance = nullptr;

    Settings *Settings::requestInstance(bool use_status_bar, bool use_navigation_bar)
    {
        if (_instance == nullptr)
        {
            _instance = new Settings(use_status_bar, use_navigation_bar);
        }
        return _instance;
    }

    Settings::Settings(bool use_status_bar, bool use_navigation_bar) : App("Settings", &img_app_settings, true, use_status_bar, use_navigation_bar),
                                                                       list1(nullptr),
                                                                       active_page(ActivePage::None)
    {
    }

    Settings::~Settings()
    {
    }

    void Settings::create_settings_ui()
    {
        lv_obj_clean(lv_scr_act());
        lv_obj_set_scroll_dir(lv_scr_act(), LV_DIR_NONE);
        lv_obj_scroll_to(lv_scr_act(), 0, 0, LV_ANIM_OFF);
        list1 = nullptr;

        lv_style_init(&style_list);
        lv_style_init(&style_list_btn);
        lv_style_init(&style_list_text);
        lv_style_init(&style_list_btn_pressed);

        // List, row, and text styles are recreated whenever the settings root is shown.
        lv_style_set_pad_all(&style_list, 5);
        lv_style_set_pad_row(&style_list, 2);
        lv_style_set_border_width(&style_list, 0);
        lv_style_set_radius(&style_list, 10);
        lv_style_set_bg_color(&style_list, lv_color_hex(0x000000));
        lv_style_set_bg_opa(&style_list, LV_OPA_COVER);

        lv_style_set_height(&style_list_btn, SETTINGS_ROW_HEIGHT);
        lv_style_set_pad_all(&style_list_btn, 16);
        lv_style_set_border_width(&style_list_btn, 0);
        lv_style_set_radius(&style_list_btn, 8);
        lv_style_set_bg_color(&style_list_btn, lv_color_hex(0x38393A));
        lv_style_set_text_font(&style_list_btn, &lv_font_montserrat_30);
        lv_style_set_text_color(&style_list_btn, lv_color_hex(0xFFFFFF));
        lv_style_set_border_width(&style_list_btn, 1);
        lv_style_set_border_side(&style_list_btn, LV_BORDER_SIDE_BOTTOM);
        lv_style_set_border_color(&style_list_btn, lv_color_hex(0x505050));

        lv_style_set_text_font(&style_list_text, &lv_font_montserrat_30);
        lv_style_set_text_color(&style_list_text, lv_color_hex(0xFFFFFF));
        lv_style_set_bg_color(&style_list_text, lv_color_hex(0x000000));
        lv_style_set_bg_opa(&style_list_text, LV_OPA_COVER);
        lv_style_set_pad_all(&style_list_text, 10);
        lv_style_set_pad_bottom(&style_list_text, 5);

        lv_style_set_bg_color(&style_list_btn_pressed, lv_color_hex(0x505050));
        lv_style_set_text_color(&style_list_btn_pressed, lv_color_hex(0xFFFFFF));
        lv_style_set_border_color(&style_list_btn_pressed, lv_color_hex(0x505050));

        lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, LV_PART_MAIN);

        list1 = lv_list_create(lv_scr_act());
        lv_obj_add_style(list1, &style_list, 0);
        lv_obj_set_size(list1, SETTINGS_LIST_WIDTH, SETTINGS_LIST_HEIGHT);
        lv_obj_center(list1);
        lv_obj_set_scrollbar_mode(list1, LV_SCROLLBAR_MODE_OFF);

        lv_obj_t *text_obj = nullptr;
        text_obj = lv_list_add_text(list1, "Wireless");
        lv_obj_add_style(text_obj, &style_list_text, 0);
        add_button_with_arrow(&WIFI, "WLAN");
        add_button_with_arrow(&BLE, "Bluetooth");
        add_button_with_arrow(LV_SYMBOL_UPLOAD, "Ethernet");

        text_obj = lv_list_add_text(list1, "Media");
        lv_obj_add_style(text_obj, &style_list_text, 0);
        add_button_with_arrow(&sound, "Sound");
        add_button_with_arrow(&backlights, "Display");

        text_obj = lv_list_add_text(list1, "More");
        lv_obj_add_style(text_obj, &style_list_text, 0);
        add_button_with_arrow(&info, "About");
    }

    void Settings::destroy_settings_ui()
    {
        if (list1)
        {
            if (lv_obj_is_valid(list1)) {
                lv_obj_del(list1);
            }
            list1 = nullptr;
            lv_style_reset(&style_list);
            lv_style_reset(&style_list_btn);
            lv_style_reset(&style_list_text);
            lv_style_reset(&style_list_btn_pressed);
        }
    }

    void Settings::add_button_with_arrow(const void *icon, const char *text)
    {
        lv_obj_t *btn = lv_list_add_button(list1, icon, text);
        lv_obj_add_style(btn, &style_list_btn, 0);
        lv_obj_add_style(btn, &style_list_btn_pressed, LV_STATE_PRESSED);
        lv_obj_add_event_cb(btn, event_handler_cb, LV_EVENT_CLICKED, this);

        lv_obj_t *arrow_img = lv_img_create(btn);
        lv_img_set_src(arrow_img, &arrow);
        lv_obj_align(arrow_img, LV_ALIGN_RIGHT_MID, -10, 0);
    }

    void Settings::event_handler_cb(lv_event_t *e)
    {
        Settings *instance = static_cast<Settings *>(lv_event_get_user_data(e));
        if (instance)
        {
            instance->event_handler(e);
        }
    }

    void Settings::open_page_async_cb(void *user_data)
    {
        const char *page_name = static_cast<const char *>(user_data);
        Settings *instance = Settings::requestInstance(true, false);
        if (instance && page_name)
        {
            instance->open_page(page_name);
        }
    }

    void Settings::event_handler(lv_event_t *e)
    {
        lv_event_code_t code = lv_event_get_code(e);
        if (code == LV_EVENT_CLICKED)
        {
            lv_obj_t *obj = static_cast<lv_obj_t *>(lv_event_get_target(e));
            const char *txt = lv_list_get_button_text(list1, obj);
            ESP_UTILS_LOGI("Clicked: %s", txt);

            if (strcmp(txt, "WLAN") == 0)
            {
                lv_async_call(open_page_async_cb, (void *)"WLAN");
            }
            else if (strcmp(txt, "Bluetooth") == 0)
            {
                lv_async_call(open_page_async_cb, (void *)"Bluetooth");
            }
            else if (strcmp(txt, "Ethernet") == 0)
            {
                lv_async_call(open_page_async_cb, (void *)"Ethernet");
            }
            else if (strcmp(txt, "Sound") == 0)
            {
                lv_async_call(open_page_async_cb, (void *)"Sound");
            }
            else if (strcmp(txt, "Display") == 0)
            {
                lv_async_call(open_page_async_cb, (void *)"Display");
            }
            else if (strcmp(txt, "About") == 0)
            {
                lv_async_call(open_page_async_cb, (void *)"About");
            }
        }
    }

    void Settings::close_active_page()
    {
        switch (active_page)
        {
        case ActivePage::Wlan:
            WlanPage::requestInstance(true, false)->close();
            break;
        case ActivePage::Bluetooth:
            BluetoothPage::requestInstance(true, false)->close();
            break;
        case ActivePage::Ethernet:
            EthernetPage::requestInstance(true, false)->close();
            break;
        case ActivePage::Sound:
            SoundPage::requestInstance(true, false)->close();
            break;
        case ActivePage::Display:
            DisplayPage::requestInstance(true, false)->close();
            break;
        case ActivePage::About:
            AboutPage::requestInstance(true, false)->close();
            break;
        case ActivePage::None:
        default:
            break;
        }
        active_page = ActivePage::None;
    }

    void Settings::open_page(const char *page_name)
    {
        close_active_page();
        destroy_settings_ui();

        if (strcmp(page_name, "WLAN") == 0)
        {
            active_page = ActivePage::Wlan;
            auto wlan = WlanPage::requestInstance(true, false);
            wlan->run();
        }
        else if (strcmp(page_name, "Bluetooth") == 0)
        {
            active_page = ActivePage::Bluetooth;
            BluetoothPage::requestInstance(true, false)->run();
        }
        else if (strcmp(page_name, "Ethernet") == 0)
        {
            active_page = ActivePage::Ethernet;
            EthernetPage::requestInstance(true, false)->run();
        }
        else if (strcmp(page_name, "Sound") == 0)
        {
            active_page = ActivePage::Sound;
            auto sound = SoundPage::requestInstance(true, false);
            sound->run();
        }
        else if (strcmp(page_name, "Display") == 0)
        {
            active_page = ActivePage::Display;
            auto display = DisplayPage::requestInstance(true, false);
            display->run();
        }
        else if (strcmp(page_name, "About") == 0)
        {
            active_page = ActivePage::About;
            auto about = AboutPage::requestInstance(true, false);
            about->run();
        }
    }

    int Settings::pmu_register_read(uint8_t devAddr, uint8_t regAddr, uint8_t *data, uint8_t len)
    {
        Settings *instance = Settings::requestInstance();
        esp_err_t ret = i2c_master_transmit_receive(instance->pmu_dev_handle, &regAddr, 1, data, len, I2C_MASTER_TIMEOUT_MS);
        if (ret != ESP_OK)
        {
            ESP_UTILS_LOGI("PMU READ FAILED!");
            return -1;
        }
        return 0;
    }

    int Settings::pmu_register_write_byte(uint8_t devAddr, uint8_t regAddr, uint8_t *data, uint8_t len)
    {
        Settings *instance = Settings::requestInstance();
        uint8_t *buffer = (uint8_t *)malloc(len + 1);
        if (!buffer)
            return -1;
        buffer[0] = regAddr;
        memcpy(&buffer[1], data, len);

        esp_err_t ret = i2c_master_transmit(instance->pmu_dev_handle, buffer, len + 1, I2C_MASTER_TIMEOUT_MS);
        free(buffer);

        if (ret != ESP_OK)
        {
            ESP_UTILS_LOGI("PMU WRITE FAILED!");
            return -1;
        }
        return 0;
    }

    bool Settings::run(void)
    {
        ESP_UTILS_LOGD("Run");
        // Always rebuild. A previous secondary page may have cleaned the screen
        // while list1 still looked valid, which left Settings blank on return.
        close_active_page();
        destroy_settings_ui();
        create_settings_ui();
        lv_obj_set_scroll_dir(lv_scr_act(), LV_DIR_NONE);
        lv_obj_scroll_to(lv_scr_act(), 0, 0, LV_ANIM_OFF);
        lv_obj_scroll_to(lv_layer_top(), 0, 0, LV_ANIM_OFF);
        return true;
    }

    bool Settings::back(void)
    {
        ESP_UTILS_LOGD("Back");
        return notifyCoreClosed();
    }

    bool Settings::close(void)
    {
        ESP_UTILS_LOGD("Close");
        close_active_page();
        destroy_settings_ui();
        return true;
    }

    bool Settings::init()
    {
        ESP_UTILS_LOGD("Init");
        wireless_mutex = xSemaphoreCreateMutex();
        if (!wireless_mutex || initNetwork() != ESP_OK) {
            ESP_UTILS_LOGE("Network init failed, wireless pages will not work");
            return true;
        }

        // With WLAN enabled the station worker starts the C6 and restores the
        // saved network immediately. Otherwise just prewarm the link for BLE.
        if (!WlanPage::requestInstance(true, false)->initStation() &&
            xTaskCreatePinnedToCore(wireless_init_task, "wireless_init", 6 * 1024, this, 1, NULL, 0) != pdPASS) {
            ESP_UTILS_LOGW("Create wireless init task failed, C6 starts on first use");
        }
        if (xTaskCreatePinnedToCore([](void *arg) {
                (void)arg;
                esp_err_t eth = net_eth_init();
                ESP_UTILS_LOGI("Ethernet start: %s", esp_err_to_name(eth));
                vTaskDelete(NULL);
            }, "eth_init", 6 * 1024, NULL, 1, NULL, 0) != pdPASS) {
            ESP_UTILS_LOGW("Create Ethernet init task failed");
        }

        // Restore the Bluetooth switch so the status icon matches NVS before the
        // Bluetooth page is opened. Scanning still starts only on that page.
        nvs_handle_t bt_handle;
        int32_t bt_enabled = 0;
        if (nvs_open("storage", NVS_READONLY, &bt_handle) == ESP_OK) {
            nvs_get_i32(bt_handle, "bt_en", &bt_enabled);
            nvs_close(bt_handle);
        }
        if (bt_enabled) {
            ble::enable();
        }

        return true;
    }

    bool Settings::deinit()
    {
        ESP_UTILS_LOGD("Deinit");
        return true;
    }

    bool Settings::pause()
    {
        ESP_UTILS_LOGD("Pause");
        return true;
    }

    bool Settings::resume()
    {
        ESP_UTILS_LOGD("Resume");
        return true;
    }

    // Local network objects only. No C6 traffic, so this is cheap enough for boot
    // and lets pages register event handlers before the C6 answers.
    esp_err_t Settings::initNetwork()
    {
        esp_err_t ret = esp_netif_init();
        if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
            ESP_UTILS_LOGE("esp_netif_init failed: %s", esp_err_to_name(ret));
            return ret;
        }

        ret = esp_event_loop_create_default();
        if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
            ESP_UTILS_LOGE("esp_event_loop_create_default failed: %s", esp_err_to_name(ret));
            return ret;
        }

        if (!wifi_sta_netif_lookup()) {
            esp_netif_create_default_wifi_sta();
            if (!wifi_sta_netif_lookup()) {
                ESP_UTILS_LOGE("Wi-Fi STA netif unavailable");
                return ESP_FAIL;
            }
        }

        apply_china_timezone();
        ret = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &network_event_handler, nullptr);
        if (ret == ESP_OK) {
            ret = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, &network_event_handler, nullptr);
        }
        if (ret == ESP_OK) {
            ret = esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, &network_event_handler, nullptr);
        }
        if (ret == ESP_OK) {
            ret = esp_event_handler_register(
                WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &network_event_handler, nullptr);
        }
        if (ret != ESP_OK) {
            ESP_UTILS_LOGE("Register network event handler failed: %s", esp_err_to_name(ret));
        }
        return ret;
    }

    // Caller holds wireless_mutex.
    esp_err_t Settings::initWifiLocked()
    {
        static bool wifi_initialized = false;

        if (!wifi_initialized) {
            wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
            esp_err_t ret = esp_wifi_init(&cfg);
            if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
                ESP_UTILS_LOGE("esp_wifi_init failed: %s", esp_err_to_name(ret));
                return ret;
            }
            wifi_initialized = true;
        }
        return waitForEsp32c6Coprocessor(8000) ? ESP_OK : ESP_ERR_TIMEOUT;
    }

    esp_err_t Settings::ensureWirelessReady()
    {
        if (!wireless_mutex) {
            return ESP_ERR_INVALID_STATE;
        }
        xSemaphoreTake(wireless_mutex, portMAX_DELAY);
        esp_err_t ret = initWifiLocked();
        xSemaphoreGive(wireless_mutex);
        return ret;
    }

    esp_err_t Settings::startWifiStation()
    {
        static bool wifi_started = false;

        if (!wireless_mutex) {
            return ESP_ERR_INVALID_STATE;
        }
        xSemaphoreTake(wireless_mutex, portMAX_DELAY);
        esp_err_t ret = initWifiLocked();
        if (ret == ESP_OK && !wifi_started) {
            ret = esp_wifi_set_mode(WIFI_MODE_STA);
            if (ret == ESP_OK) {
                ret = esp_wifi_start();
            }
            if (ret == ESP_OK) {
                wifi_started = true;
                ESP_UTILS_LOGI("Wi-Fi station started");
            } else {
                ESP_UTILS_LOGE("Start Wi-Fi station failed: %s", esp_err_to_name(ret));
            }
        }
        xSemaphoreGive(wireless_mutex);
        return ret;
    }

    bool Settings::isWifiConnected()
    {
        return s_wifi_connected;
    }

    void Settings::pollTimeSync()
    {
        static uint8_t wait_seconds = 0;
        const bool network_up = s_wifi_connected.load() || net_eth_got_ip();
        if (!network_up) {
            wait_seconds = 0;
            return;
        }
        start_time_sync_once();
        if (s_time_synced) {
            wait_seconds = 0;
            return;
        }
        if (++wait_seconds < 15) {
            return;
        }
        wait_seconds = 0;
        if (esp_sntp_enabled() && esp_sntp_restart()) {
            ESP_UTILS_LOGW("SNTP not synchronized, retry now");
        }
    }

    void Settings::wireless_init_task(void *arg)
    {
        Settings *self = static_cast<Settings *>(arg);
        esp_err_t ret = self->ensureWirelessReady();
        ESP_UTILS_LOGI("Background C6 bring-up: %s", esp_err_to_name(ret));
        vTaskDelete(NULL);
    }
} // namespace esp_brookesia::apps
