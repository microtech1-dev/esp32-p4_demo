#pragma once

#include "esp_brookesia.hpp"
#include "lvgl.h"
#include <atomic>
#include <mutex>
#include <vector>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_mac.h"
#include <string.h>
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif_net_stack.h"
#include "esp_netif.h"

namespace esp_brookesia::apps {
    class Settings;
}

namespace esp_brookesia::apps {

class WlanPage : public systems::phone::App {
public:
    enum WifiState {
        WIFIOPEN,
        WIFICLOSE,
        WIFISCAN,
        CONNECTED,
        CONNECTING,
        DISCONNECT,
    };


    static WlanPage *requestInstance(bool use_status_bar = true, bool use_navigation_bar = true);

    WlanPage(bool use_status_bar, bool use_navigation_bar);
    virtual ~WlanPage();

    bool run() override;
    bool back() override;
    bool close() override;
    bool initStation();

    void toggleWifiUI(WifiState visible);

private:

    typedef struct {
        int index;
        void *self;
    } btn_user_data_t;

    static constexpr size_t DEFAULT_SCAN_LIST_SIZE = 16;
    struct AccessPoint {
        char ssid[33];
        int8_t rssi;
        uint8_t channel;
    };
    struct StationMessage {
        enum Kind { Enable, Disable, Scan, Join, Associated, GotIP, Lost } kind;
        char ssid[33];
        char password[64];
        uint8_t channel;
        uint8_t reason;
    };

    static WlanPage *_instance;
    int wifi_status_icon_state = 0;

    lv_obj_t *label;
    lv_obj_t *list1;
    lv_obj_t *status_btn;
    lv_obj_t *wlan_switch;
    lv_obj_t *wifi_icon;

    static lv_obj_t *ta;
    static lv_obj_t *kb;
    

    // UI controls that are updated from scan/connect callbacks.
    lv_obj_t *connected_text;
    lv_obj_t *conn_btn;
    lv_obj_t *available_text;
    std::vector<lv_obj_t *> wifi_btns;

    // Styles are owned by the page and reset when the page closes.
    lv_style_t style_list;
    lv_style_t style_list_btn;
    lv_style_t style_list_text;
    lv_style_t style_list_btn_pressed;
    bool styles_ready = false;

    // UI and ESP events enqueue requests; only the worker calls the C6.
    QueueHandle_t messages = nullptr;
    bool post(const StationMessage &msg);
    lv_timer_t *ui_timer = nullptr;
    std::atomic<bool> page_active{false};
    std::atomic<bool> scan_refresh_pending{false};
    std::atomic<bool> state_refresh_pending{false};

    std::mutex snapshot_lock;
    AccessPoint scan_results[DEFAULT_SCAN_LIST_SIZE] = {};
    AccessPoint ap_info[DEFAULT_SCAN_LIST_SIZE] = {}; // LVGL's copy, stable while editing
    uint16_t scanned_ap_count = 0;
    WifiState station_state = WIFICLOSE;
    char station_ssid[33] = {};
    int wifi_index = 0;
    std::atomic<bool> editing{false};

    void CreateWifiUI();
    static void ui_timer_cb(lv_timer_t *timer);
    static void wifi_scan_cb(lv_timer_t * timer);
    static void wifi_btn_cb(lv_event_t * e);

    static void wifi_task(void *arg);

    static void wifi_state_cb(void *param);
    static void wifi_event_handler(void *arg, esp_event_base_t event_base,\
                                int32_t event_id, void *event_data);

    bool OpenWifi();
    bool CloseWifi();

    // Password input and keyboard helpers.
    static void kb_event_cb(lv_event_t *e);
    static void ta_event_cb(lv_event_t *e);

    // NVS keys for page-level settings.
    #define NVS_STORAGE_NAMESPACE           "storage"
    #define NVS_KEY_WIFI_ENABLE             "wifi_en"

    std::map<std::string, int32_t> _nvs_param_map;

    bool loadNvsParam(void);
    bool setNvsParam(std::string key, int value);
};

} // namespace esp_brookesia::apps
