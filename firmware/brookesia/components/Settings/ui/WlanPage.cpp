#include "WlanPage.hpp"
#include "../Settings.hpp"
#include "BleCentral.hpp"

#define ESP_UTILS_LOG_TAG "BS:WlanPage"
#include "esp_lib_utils.h"
#include "esp_timer.h"
#include "nvs.h"

#include <algorithm>
#include <stdlib.h>

LV_IMG_DECLARE(wifi_1);
LV_IMG_DECLARE(wifi_2);
LV_IMG_DECLARE(wifi_3);
LV_IMG_DECLARE(wifi_4);

namespace esp_brookesia::apps
{
    static constexpr int SETTINGS_PAGE_MARGIN = 40;
    static constexpr int SETTINGS_LIST_WIDTH = BSP_LCD_H_RES - SETTINGS_PAGE_MARGIN * 2;
    static constexpr int SETTINGS_LIST_HEIGHT = BSP_LCD_V_RES - 220;
    static constexpr int SETTINGS_ROW_HEIGHT = 88;

    WlanPage *WlanPage::_instance = nullptr;

    lv_obj_t *WlanPage::ta = nullptr;
    lv_obj_t *WlanPage::kb = nullptr;

    WlanPage *WlanPage::requestInstance(bool use_status_bar, bool use_navigation_bar)
    {
        if (_instance == nullptr)
        {
            _instance = new WlanPage(use_status_bar, use_navigation_bar);
        }
        return _instance;
    }

    WlanPage::WlanPage(bool use_status_bar, bool use_navigation_bar)
        : App("WLAN", nullptr, true, use_status_bar, use_navigation_bar),
          label(nullptr), list1(nullptr),
          connected_text(nullptr), conn_btn(nullptr), available_text(nullptr)
    {
        status_btn = nullptr;
        wlan_switch = nullptr;
        wifi_icon = nullptr;
    }

    WlanPage::~WlanPage() {}

    bool WlanPage::run()
    {
        ESP_UTILS_LOGI("WlanPage Run");
        if (list1 || kb || ta || ui_timer) {
            close();
        }
        page_active = true;
        if (!messages) {
            initStation();
        }

        state_refresh_pending = false;
        scan_refresh_pending = false;
        CreateWifiUI();

        // Restore the persisted Wi-Fi switch state after the UI exists.
        if (_nvs_param_map[NVS_KEY_WIFI_ENABLE]) {
            OpenWifi();
        } 

        return true;
    }

    bool WlanPage::back()
    {
        ESP_UTILS_LOGI("WlanPage Back");
        
        return notifyCoreClosed();
    }

    bool WlanPage::close()
    {
        ESP_UTILS_LOGI("WlanPage Close");
        page_active = false;
        editing = false;
        if (ui_timer) {
            lv_timer_delete(ui_timer);
            ui_timer = nullptr;
        }

        if (label)
        {
            if (lv_obj_is_valid(label)) {
                lv_obj_del(label);
            }
            label = nullptr;
        }
        if (kb)
        {
            if (lv_obj_is_valid(kb)) {
                lv_obj_del(kb);
            }
            kb = nullptr;
        }
        if (ta)
        {
            if (lv_obj_is_valid(ta)) {
                lv_obj_del(ta);
            }
            ta = nullptr;
        }
        if (list1)
        {
            if (lv_obj_is_valid(list1)) {
                lv_obj_del(list1);
            }
            list1 = nullptr;
            connected_text = nullptr;
            conn_btn = nullptr;
            available_text = nullptr;
            status_btn = nullptr;
            wlan_switch = nullptr;
            wifi_icon = nullptr;
            wifi_btns.clear();
            if (styles_ready) {
                lv_style_reset(&style_list);
                lv_style_reset(&style_list_btn);
                lv_style_reset(&style_list_text);
                lv_style_reset(&style_list_btn_pressed);
                styles_ready = false;
            }
        }

        lv_obj_set_scroll_dir(lv_scr_act(), LV_DIR_NONE);
        lv_obj_scroll_to(lv_scr_act(), 0, 0, LV_ANIM_OFF);
        lv_obj_scroll_to(lv_layer_top(), 0, 0, LV_ANIM_OFF);
        return true;
    }


    void WlanPage::CreateWifiUI()
    {
        lv_obj_clean(lv_scr_act());
        // A previous keyboard session can leave the screen scrolled. The list is
        // then drawn above the visible area and the page looks black.
        lv_obj_set_scroll_dir(lv_scr_act(), LV_DIR_NONE);
        lv_obj_scroll_to(lv_scr_act(), 0, 0, LV_ANIM_OFF);

        if (styles_ready) {
            lv_style_reset(&style_list);
            lv_style_reset(&style_list_btn);
            lv_style_reset(&style_list_text);
            lv_style_reset(&style_list_btn_pressed);
        }
        styles_ready = true;
        lv_style_init(&style_list);
        lv_style_init(&style_list_btn);
        lv_style_init(&style_list_text);
        lv_style_init(&style_list_btn_pressed);

        lv_style_set_pad_all(&style_list, 5);
        lv_style_set_pad_row(&style_list, 2);
        lv_style_set_border_width(&style_list, 0);
        lv_style_set_radius(&style_list, 10);
        lv_style_set_bg_color(&style_list, lv_color_hex(0x000000));
        lv_style_set_bg_opa(&style_list, LV_OPA_COVER);

        lv_style_set_height(&style_list_btn, SETTINGS_ROW_HEIGHT);
        lv_style_set_pad_all(&style_list_btn, 16);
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

        static lv_style_t style_status;
        static bool style_status_ready = false;
        if (!style_status_ready) {
            lv_style_init(&style_status);
            style_status_ready = true;
        }
        lv_style_set_text_font(&style_status, &lv_font_montserrat_30);
        lv_style_set_text_color(&style_status, lv_color_hex(0x00BFFF));
        lv_style_set_bg_color(&style_status, lv_color_hex(0x38393A));
        lv_style_set_bg_opa(&style_status, LV_OPA_COVER);
        lv_style_set_pad_all(&style_status, 10);

        status_btn = lv_list_add_btn(list1, LV_SYMBOL_LEFT, "back");
        lv_obj_add_style(status_btn, &style_status, 0);
        lv_obj_add_event_cb(status_btn, [](lv_event_t *e)
                            {
        (void)e;
        ESP_UTILS_LOGI("Goback clicked!");
        lv_async_call([](void *param) {
            (void)param;
            auto settings = Settings::requestInstance(true, false);
            settings->run();
        }, nullptr); }, LV_EVENT_CLICKED, nullptr);
         
        lv_obj_t * wifi_ant_btn = lv_button_create(status_btn);
        lv_obj_add_style(wifi_ant_btn, &style_status, 0);
        lv_obj_set_user_data(wifi_ant_btn, (void*)0);
        
        lv_obj_add_event_cb(wifi_ant_btn, [](lv_event_t *e)
        {
            (void)e;
        }, LV_EVENT_CLICKED, nullptr);

        lv_obj_t *text_obj = lv_list_add_text(list1, "Status");
        lv_obj_add_style(text_obj, &style_list_text, 0);

        lv_obj_t *wlan_btn = lv_list_add_btn(list1, nullptr, "WLAN");
        lv_obj_add_style(wlan_btn, &style_list_btn, 0);

        wlan_switch = lv_switch_create(wlan_btn);
        lv_obj_align_to(wlan_switch, wlan_btn, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_remove_state(wlan_switch, LV_STATE_CHECKED);
        
        lv_obj_add_event_cb(wlan_switch, [](lv_event_t *e)
        {
            lv_obj_t *sw = static_cast<lv_obj_t *>(lv_event_get_target(e));
            bool checked = lv_obj_has_state(sw, LV_STATE_CHECKED);
            auto page = WlanPage::requestInstance();

            if (checked) page->toggleWifiUI(WIFIOPEN);
            else page->toggleWifiUI(WIFICLOSE);
        }, 
        LV_EVENT_VALUE_CHANGED, nullptr);

        lv_obj_add_state(wlan_btn, LV_STATE_DISABLED);
        // lv_obj_add_state(conn_btn, LV_STATE_DISABLED);

        ta = lv_textarea_create(lv_layer_top());
        lv_obj_add_flag(ta, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(ta, BSP_LCD_H_RES - 160, 72);
        lv_obj_align(ta, LV_ALIGN_TOP_MID, 0, 120);

        lv_textarea_set_password_mode(ta, true);
        lv_textarea_set_password_show_time(ta, 1500);
        lv_textarea_set_max_length(ta, 63);
        lv_textarea_set_one_line(ta, true);
        lv_textarea_set_placeholder_text(ta, "Enter password...");

        lv_obj_set_style_border_color(ta, lv_color_hex(0x555555), LV_PART_MAIN);
        lv_obj_set_style_border_width(ta, 2, LV_PART_MAIN);
        lv_obj_set_style_radius(ta, 5, LV_PART_MAIN);
        lv_obj_set_style_text_color(ta, lv_color_hex(0xFFFFFF), LV_PART_MAIN);

        lv_obj_set_style_bg_color(ta, lv_color_hex(0x181818), static_cast<lv_style_prop_t>(LV_PART_CURSOR) | static_cast<lv_style_prop_t>(LV_STATE_DEFAULT));

        lv_obj_set_style_text_color(ta, lv_color_hex(0xAAAAAA), LV_PART_TEXTAREA_PLACEHOLDER);

        lv_obj_set_style_text_font(ta, &lv_font_montserrat_20, LV_PART_MAIN);
        lv_obj_set_style_text_font(ta, &lv_font_montserrat_20, LV_PART_TEXTAREA_PLACEHOLDER);

        lv_obj_add_event_cb(ta, ta_event_cb, LV_EVENT_ALL, this);

        kb = lv_keyboard_create(lv_layer_top());
        lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(kb, BSP_LCD_H_RES - 80, 420);
        lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, -40);

        lv_obj_set_style_bg_color(kb, lv_color_hex(0x181818), 0);
        lv_obj_set_style_border_color(kb, lv_color_hex(0x555555), 0);
        lv_obj_set_style_border_width(kb, 2, 0);
        lv_obj_set_style_radius(kb, 5, 0);
        // LVGL 9 draws keyboard keys itself. They are not child objects.
        lv_obj_set_style_bg_color(kb, lv_color_hex(0x333333), LV_PART_ITEMS);
        lv_obj_set_style_text_color(kb, lv_color_hex(0xFFFFFF), LV_PART_ITEMS);
        lv_obj_set_style_border_color(kb, lv_color_hex(0x555555), LV_PART_ITEMS);
        lv_obj_set_style_border_width(kb, 1, LV_PART_ITEMS);
        lv_obj_set_style_radius(kb, 5, LV_PART_ITEMS);
        lv_keyboard_set_textarea(kb, ta);

        lv_obj_add_event_cb(kb, kb_event_cb, LV_EVENT_ALL, this);

        ui_timer = lv_timer_create(ui_timer_cb, 50, this);
    }

    // LVGL thread: picks up results posted by wifi_task and the event handler.
    void WlanPage::ui_timer_cb(lv_timer_t *timer)
    {
        WlanPage *self = static_cast<WlanPage *>(lv_timer_get_user_data(timer));
        if (!self->_nvs_param_map[NVS_KEY_WIFI_ENABLE]) {
            return;
        }
        if (self->scan_refresh_pending.exchange(false)) {
            wifi_scan_cb(timer);
        }
        if (self->state_refresh_pending.exchange(false)) {
            wifi_state_cb(self);
        }
    }

    bool WlanPage::OpenWifi()
    {
        ESP_UTILS_LOGI("WlanPage OpenWifi");

        if (wlan_switch) {
            lv_obj_add_state(wlan_switch, LV_STATE_CHECKED);
        }

        // Show cached results immediately, even while DHCP is in progress.
        scan_refresh_pending = true;
        return post({StationMessage::Enable}) && post({StationMessage::Scan});
    }

    bool WlanPage::CloseWifi()
    {
        ESP_UTILS_LOGI("WlanPage CloseWifi");
        post({StationMessage::Disable});
        editing = false;
        lv_obj_add_flag(ta, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
        
        if (connected_text)
            lv_obj_add_flag(connected_text, LV_OBJ_FLAG_HIDDEN);
        if (conn_btn)
            lv_obj_add_flag(conn_btn, LV_OBJ_FLAG_HIDDEN);
        if (available_text)
            lv_obj_add_flag(available_text, LV_OBJ_FLAG_HIDDEN);
        for (auto btn : wifi_btns)
        {
            if (btn)
                lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
        }

        return true;
    }

    void WlanPage::toggleWifiUI(WifiState visible)
    {
        if (visible == WIFIOPEN) 
        {
            _nvs_param_map[NVS_KEY_WIFI_ENABLE] = true;
            setNvsParam(NVS_KEY_WIFI_ENABLE, true);
            printf("WIFIOPEN \r\n");
            OpenWifi();
        }
        else if(visible == WIFICLOSE) {
            printf("WIFICLOSE \r\n");
            _nvs_param_map[NVS_KEY_WIFI_ENABLE] = false;
            setNvsParam(NVS_KEY_WIFI_ENABLE, false);
            CloseWifi();
        }
    }
    // Runs on the LVGL thread after Wi-Fi state changes.
    void WlanPage::wifi_state_cb(void *param)
    {
        WlanPage *self = static_cast<WlanPage *>(param);
        if (!self || !self->page_active || !self->conn_btn) {
            return;
        }
        WifiState state;
        char ssid[33];
        {
            std::lock_guard<std::mutex> guard(self->snapshot_lock);
            state = self->station_state;
            strlcpy(ssid, self->station_ssid, sizeof(ssid));
        }
        if (!ssid[0] || state == WIFICLOSE) {
            lv_obj_add_flag(self->connected_text, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(self->conn_btn, LV_OBJ_FLAG_HIDDEN);
            return;
        }
        lv_label_set_text(self->connected_text, state == CONNECTED ? "Connected WLAN" :
                          state == CONNECTING ? "Connecting..." : "Connection failed");
        lv_list_set_button_text(self->list1, self->conn_btn, ssid);
        lv_label_set_text(self->wifi_icon, state == CONNECTED ? LV_SYMBOL_OK :
                          state == CONNECTING ? "" : LV_SYMBOL_CLOSE);
        lv_obj_remove_flag(self->connected_text, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(self->conn_btn, LV_OBJ_FLAG_HIDDEN);
    }

    // Handles AP list button events and owns the per-button user_data lifetime.
    void WlanPage::wifi_btn_cb(lv_event_t * e)
    {
        lv_event_code_t event_code = lv_event_get_code(e);
        btn_user_data_t *ud = (btn_user_data_t *)lv_event_get_user_data(e);
        if (!ud) {
            return;
        }
        if (event_code == LV_EVENT_DELETE) {
            free(ud);
            return;
        }
        WlanPage *page = static_cast<WlanPage *>(ud->self);
        if (!page || !page->page_active) {
            return;
        }
        // When a network in the list is pressed
        if(event_code == LV_EVENT_SHORT_CLICKED) {
            page->wifi_index = ud->index;

            page->editing = true;
            ESP_UTILS_LOGI("Selected SSID: %s", page->ap_info[page->wifi_index].ssid);

            // Keep the AP list on screen. The keyboard sits on the top layer, so
            // dismissing it cannot leave the page blank.
            lv_textarea_set_text(ta, "");
            lv_obj_remove_flag(ta, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(kb, LV_OBJ_FLAG_HIDDEN);
            lv_keyboard_set_textarea(kb, ta);
            lv_obj_add_state(ta, LV_STATE_FOCUSED);
            lv_obj_move_foreground(kb);
            lv_obj_move_foreground(ta);

        }
    }

    // Rebuilds the connected/available AP list after a background scan completes.
    void WlanPage::wifi_scan_cb(lv_timer_t * timer) {
        
        WlanPage *self = static_cast<WlanPage *>(timer->user_data);
        if (!self || !self->page_active || !self->list1) {
            return;
        }
        // Rebuilding the list while the password keyboard is open hides the
        // input and can leave the screen blank after the keyboard closes.
        if (ta && lv_obj_is_valid(ta) && !lv_obj_has_flag(ta, LV_OBJ_FLAG_HIDDEN)) {
            self->scan_refresh_pending = true;
            return;
        }

        if (self->connected_text) {
            lv_obj_del(self->connected_text);
            self->connected_text = nullptr;
        }
        if (self->conn_btn) {
            lv_obj_del(self->conn_btn);
            self->conn_btn = nullptr;
            self->wifi_icon = nullptr;
        }
        if (self->available_text) {
            lv_obj_del(self->available_text);
            self->available_text = nullptr;
        }
        for (auto btn : self->wifi_btns) {
            if (btn) {
                lv_obj_del(btn);
            }
        }
        self->wifi_btns.clear();

        // Connected WLAN
        self->connected_text = lv_list_add_text(self->list1, "Connected WLAN");
        lv_obj_add_style(self->connected_text, &self->style_list_text, 0);
        lv_obj_add_flag(self->connected_text, LV_OBJ_FLAG_HIDDEN);

        self->conn_btn = lv_list_add_btn(self->list1, nullptr,"SSID");
        lv_obj_add_style(self->conn_btn, &self->style_list_btn, 0);
        lv_obj_add_flag(self->conn_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(self->conn_btn, LV_OBJ_FLAG_CLICKABLE);

        self->wifi_icon = lv_label_create(self->conn_btn);
        lv_label_set_text(self->wifi_icon, LV_SYMBOL_CLOSE); //LV_SYMBOL_OK
        lv_obj_align(self->wifi_icon, LV_ALIGN_RIGHT_MID, -20, 0);
        lv_obj_set_style_text_font(self->wifi_icon, &lv_font_montserrat_30, 0);
        // Available WLAN
        self->available_text = lv_list_add_text(self->list1, "Available WLAN");
        lv_obj_add_style(self->available_text, &self->style_list_text, 0);

        uint16_t display_count;
        {
            std::lock_guard<std::mutex> guard(self->snapshot_lock);
            display_count = self->scanned_ap_count;
            memcpy(self->ap_info, self->scan_results, sizeof(self->ap_info));
        }

        for (int i = 0; i < display_count; i++)
        {
            if (self->ap_info[i].ssid[0] == '\0') {
                continue;
            }
            lv_obj_t *wifi_btn = lv_list_add_btn(self->list1, nullptr, (const char *)self->ap_info[i].ssid);
            lv_obj_add_style(wifi_btn, &self->style_list_btn, 0);
            lv_obj_add_style(wifi_btn, &self->style_list_btn_pressed, LV_STATE_PRESSED);
            
            lv_obj_t *icon = lv_img_create(wifi_btn);
            // Inclusive thresholds. The old ranges left gaps at -25/-50/-75 and
            // treated every ordinary indoor RSSI as one bar.
            const int rssi = self->ap_info[i].rssi;
            if (rssi >= -55) {
                lv_img_set_src(icon, &wifi_4);
            } else if (rssi >= -67) {
                lv_img_set_src(icon, &wifi_3);
            } else if (rssi >= -78) {
                lv_img_set_src(icon, &wifi_2);
            } else {
                lv_img_set_src(icon, &wifi_1);
            }
            lv_obj_t *rssi_lbl = lv_label_create(wifi_btn);
            lv_label_set_text_fmt(rssi_lbl, "%d", rssi);
            lv_obj_set_style_text_font(rssi_lbl, &lv_font_montserrat_20, 0);
            lv_obj_set_style_text_color(rssi_lbl, lv_color_hex(0xAAAAAA), 0);
            lv_obj_align(rssi_lbl, LV_ALIGN_RIGHT_MID, -44, 0);

            btn_user_data_t *ud = (btn_user_data_t *)malloc(sizeof(btn_user_data_t));
            if (!ud) {
                ESP_UTILS_LOGW("Allocate Wi-Fi button user data failed");
                lv_obj_del(wifi_btn);
                continue;
            }

            ud->index = i;
            ud->self = self;
            lv_obj_add_event_cb(wifi_btn,wifi_btn_cb, LV_EVENT_ALL, ud);
            lv_obj_align(icon, LV_ALIGN_RIGHT_MID, 0, 0);

            self->wifi_btns.push_back(wifi_btn);
        }

        wifi_state_cb(self);
    }

    // Keyboard READY/CANCEL hides the input and lets wifi_task perform the blocking connect.
    void WlanPage::kb_event_cb(lv_event_t *e)
    {
        WlanPage *self = (WlanPage *)lv_event_get_user_data(e);
        lv_event_code_t code = lv_event_get_code(e);

        if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
            // Copy before any hide. Hiding the textarea can clear or defocus it.
            const char *typed = (ta && lv_obj_is_valid(ta)) ? lv_textarea_get_text(ta) : "";
            if (code == LV_EVENT_READY && (!typed || strlen(typed) < 8 || strlen(typed) > 63)) {
                // WPA passwords are at least 8 characters. Keep the keyboard up
                // so a missed key press does not dismiss the page into a blank screen.
                ESP_UTILS_LOGW("Invalid WPA passphrase length");
                return;
            }

            if (code == LV_EVENT_READY) {
                const auto &ap = self->ap_info[self->wifi_index];
                StationMessage msg = {StationMessage::Join};
                strlcpy(msg.ssid, ap.ssid, sizeof(msg.ssid));
                strlcpy(msg.password, typed, sizeof(msg.password));
                msg.channel = ap.channel;
                if (!self->post(msg)) {
                    return;
                }
            }
            self->editing = false;
            lv_textarea_set_text(ta, "");

            if (self->kb && lv_obj_is_valid(self->kb)) {
                lv_obj_add_flag(self->kb, LV_OBJ_FLAG_HIDDEN);
            }
            if (self->ta && lv_obj_is_valid(self->ta)) {
                lv_obj_add_flag(self->ta, LV_OBJ_FLAG_HIDDEN);
            }
            if (self->list1 && lv_obj_is_valid(self->list1)) {
                lv_obj_remove_flag(self->list1, LV_OBJ_FLAG_HIDDEN);
                lv_obj_invalidate(self->list1);
            }
            lv_obj_set_scroll_dir(lv_scr_act(), LV_DIR_NONE);
            lv_obj_scroll_to(lv_scr_act(), 0, 0, LV_ANIM_OFF);
            lv_obj_scroll_to(lv_layer_top(), 0, 0, LV_ANIM_OFF);
            lv_obj_invalidate(lv_scr_act());
        }
    }

    // Textarea focus controls keyboard visibility.
    void WlanPage::ta_event_cb(lv_event_t * e) 
    {
        WlanPage *self = (WlanPage *)lv_event_get_user_data(e);
        lv_obj_t * ta = (lv_obj_t*)lv_event_get_target(e);

        if (lv_event_get_code(e) == LV_EVENT_FOCUSED) {
            lv_obj_remove_flag(kb, LV_OBJ_FLAG_HIDDEN);
            lv_keyboard_set_textarea(kb, ta);
        }
        else if (lv_event_get_code(e) == LV_EVENT_DEFOCUSED) {
            if (!self->editing.exchange(false)) {
                return;
            }
            if (self->list1 && lv_obj_is_valid(self->list1)) {
                lv_obj_remove_flag(self->list1, LV_OBJ_FLAG_HIDDEN);
            }
            if (kb && lv_obj_is_valid(kb)) {
                lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
                lv_keyboard_set_textarea(kb, NULL);
            }
            if (ta && lv_obj_is_valid(ta)) {
                lv_obj_add_flag(ta, LV_OBJ_FLAG_HIDDEN);
            }
            lv_obj_scroll_to(lv_scr_act(), 0, 0, LV_ANIM_OFF);
            lv_obj_scroll_to(lv_layer_top(), 0, 0, LV_ANIM_OFF);
        }
    }

    bool WlanPage::post(const StationMessage &msg)
    {
        if (messages && xQueueSend(messages, &msg, 0) == pdTRUE) {
            return true;
        }
        ESP_UTILS_LOGW("Wi-Fi queue unavailable, event %d", msg.kind);
        return false;
    }

    // The station outlives the page. Never tear down its event handlers when
    // navigating to Bluetooth, especially between association and DHCP.
    bool WlanPage::initStation()
    {
        if (messages) {
            return _nvs_param_map[NVS_KEY_WIFI_ENABLE];
        }
        _nvs_param_map[NVS_KEY_WIFI_ENABLE] = false;
        loadNvsParam();
        messages = xQueueCreate(12, sizeof(StationMessage));
        if (!messages) {
            return false;
        }
        esp_err_t ret = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, this);
        if (ret == ESP_OK) {
            ret = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, this);
        }
        if (ret != ESP_OK || xTaskCreate(wifi_task, "wifi_task", 6 * 1024, this, 5, nullptr) != pdPASS) {
            ESP_UTILS_LOGE("Wi-Fi worker init failed");
            esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler);
            esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler);
            vQueueDelete(messages);
            messages = nullptr;
            return false;
        }
        return _nvs_param_map[NVS_KEY_WIFI_ENABLE] && post({StationMessage::Enable});
    }

    void WlanPage::wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
    {
        auto *self = static_cast<WlanPage *>(arg);
        if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
            self->post({StationMessage::GotIP});
        } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
            auto *ap = static_cast<wifi_event_sta_connected_t *>(data);
            StationMessage msg = {StationMessage::Associated};
            memcpy(msg.ssid, ap->ssid, std::min<size_t>(ap->ssid_len, sizeof(msg.ssid) - 1));
            msg.channel = ap->channel;
            self->post(msg);
        } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
            StationMessage msg = {StationMessage::Lost};
            msg.reason = static_cast<wifi_event_sta_disconnected_t *>(data)->reason;
            self->post(msg);
        }
    }

    void WlanPage::wifi_task(void *arg)
    {
        auto *self = static_cast<WlanPage *>(arg);
        using Msg = StationMessage;
        enum class Phase { Off, Idle, Leaving, Joining, Dhcp, Online, Retry };
        Phase phase = Phase::Off;
        bool scan_pending = false;
        int scan_retries = 0;
        int retries = 0;
        int64_t deadline = 0;
        int64_t next_scan = 0;
        int64_t started = 0;
        wifi_config_t config = {};
        // Keep the large scan array off the task stack; only this task writes it.
        static wifi_ap_record_t records[DEFAULT_SCAN_LIST_SIZE];
        auto publish = [&](WifiState state) {
            std::lock_guard<std::mutex> guard(self->snapshot_lock);
            self->station_state = state;
            memcpy(self->station_ssid, config.sta.ssid, sizeof(config.sta.ssid));
            self->station_ssid[32] = '\0';
            self->state_refresh_pending = true;
        };
        auto failed = [&]() {
            ble::yieldRadio(false);
            if (retries < 2 && !self->editing && config.sta.ssid[0]) {
                phase = Phase::Retry;
                deadline = esp_timer_get_time() + (++retries * 300000LL);
                publish(CONNECTING);
            } else {
                phase = Phase::Idle;
                publish(DISCONNECT);
            }
        };
        auto join = [&](bool update_config) {
            // The scanned channel is a hint, not a BSSID lock. FAST_SCAN
            // falls back to other channels if the AP has moved.
            config.sta.scan_method = WIFI_FAST_SCAN;
            esp_err_t ret = update_config ? esp_wifi_set_config(WIFI_IF_STA, &config) : ESP_OK;
            if (ret != ESP_OK) {
                ESP_UTILS_LOGW("Set Wi-Fi config failed: %s", esp_err_to_name(ret));
                phase = Phase::Idle;
                publish(DISCONNECT);
                return;
            }
            started = esp_timer_get_time();
            phase = Phase::Joining;
            deadline = started + 8000000;
            publish(CONNECTING);
            ble::yieldRadio(true);
            ESP_UTILS_LOGI("Wi-Fi fast join channel %u, attempt %d", config.sta.channel, retries + 1);
            ret = esp_wifi_connect();
            if (ret != ESP_OK) {
                ESP_UTILS_LOGW("Wi-Fi connect: %s", esp_err_to_name(ret));
                failed();
            }
        };

        for (;;) {
            Msg msg = {};
            const bool waiting = scan_pending || phase == Phase::Retry || phase == Phase::Joining ||
                                 phase == Phase::Leaving || phase == Phase::Dhcp;
            if (xQueueReceive(self->messages, &msg, waiting ? pdMS_TO_TICKS(50) : portMAX_DELAY) == pdTRUE) {
                switch (msg.kind) {
                case Msg::Enable: {
                    if (phase != Phase::Off && phase != Phase::Idle) {
                        break; // Reopening WLAN must not disconnect an active station.
                    }
                    if (phase == Phase::Off) {
                        if (Settings::requestInstance()->startWifiStation() != ESP_OK) {
                            ESP_UTILS_LOGE("Station startup failed");
                            publish(DISCONNECT);
                            break;
                        }
                        esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
                    }
                    phase = Phase::Idle;
                    retries = 0;
                    config = {};
                    if (esp_wifi_get_config(WIFI_IF_STA, &config) == ESP_OK && config.sta.ssid[0]) {
                        join(config.sta.scan_method != WIFI_FAST_SCAN);
                    } else {
                        publish(DISCONNECT);
                    }
                    break;
                }
                case Msg::Disable:
                    scan_pending = false;
                    if (phase != Phase::Off) {
                        phase = Phase::Off;
                        esp_wifi_disconnect();
                    }
                    ble::yieldRadio(false);
                    config = {};
                    publish(WIFICLOSE);
                    break;
                case Msg::Scan:
                    scan_pending = phase != Phase::Off;
                    next_scan = 0;
                    scan_retries = 0;
                    break;
                case Msg::Join: {
                    if (phase == Phase::Off) {
                        break;
                    }
                    config = {};
                    memcpy(config.sta.ssid, msg.ssid, sizeof(config.sta.ssid));
                    memcpy(config.sta.password, msg.password, sizeof(config.sta.password));
                    config.sta.channel = msg.channel;
                    config.sta.pmf_cfg.capable = true;
                    retries = 0;
                    if (phase == Phase::Leaving) {
                        break; // Replace the pending target without a second disconnect.
                    }
                    if (phase == Phase::Joining || phase == Phase::Dhcp || phase == Phase::Online) {
                        phase = Phase::Leaving;
                        publish(CONNECTING);
                        if (esp_wifi_disconnect() == ESP_OK) {
                            deadline = esp_timer_get_time() + 800000;
                            break;
                        }
                    }
                    join(true);
                    break;
                }
                case Msg::Associated:
                    if (phase == Phase::Joining && !memcmp(msg.ssid, config.sta.ssid, sizeof(config.sta.ssid))) {
                        phase = Phase::Dhcp;
                        deadline = esp_timer_get_time() + 15000000;
                        ble::yieldRadio(false); // DHCP does not require exclusive scan time.
                        ESP_UTILS_LOGI("Wi-Fi associated on channel %u, waiting for IP", msg.channel);
                    }
                    break;
                case Msg::GotIP:
                    if (phase == Phase::Joining || phase == Phase::Dhcp || phase == Phase::Online) {
                        phase = Phase::Online;
                        retries = 0;
                        ble::yieldRadio(false);
                        publish(CONNECTED);
                        ESP_UTILS_LOGI("Wi-Fi got IP, last attempt %ld ms",
                                       (long)((esp_timer_get_time() - started) / 1000));
                    }
                    break;
                case Msg::Lost:
                    ESP_UTILS_LOGI("Wi-Fi disconnected, reason %u", msg.reason);
                    if (phase == Phase::Leaving) {
                        join(true); // Acknowledge the old link before applying the new credentials.
                    } else if (phase == Phase::Joining || phase == Phase::Dhcp || phase == Phase::Online) {
                        if (phase == Phase::Joining &&
                            (msg.reason == WIFI_REASON_ASSOC_LEAVE || msg.reason == WIFI_REASON_STA_LEAVING)) {
                            break; // Late acknowledgement of an intentional disconnect.
                        }
                        failed();
                    }
                    break;
                }
                // Drain pending user commands and link events before starting a blocking scan.
                continue;
            }

            const int64_t now = esp_timer_get_time();
            if (phase == Phase::Leaving && now >= deadline) {
                join(true);
            } else if ((phase == Phase::Joining || phase == Phase::Dhcp) && now >= deadline) {
                ESP_UTILS_LOGW("Wi-Fi connection timed out");
                esp_wifi_disconnect();
                failed();
            } else if (phase == Phase::Retry && now >= deadline) {
                if (self->editing) {
                    phase = Phase::Idle;
                    publish(DISCONNECT);
                } else if (ble::status().link != ble::Link::Connecting) {
                    join(false);
                }
            }
            if (!scan_pending || !self->page_active) {
                scan_pending = false;
                continue;
            }
            if (now < next_scan || self->editing || ble::status().link == ble::Link::Connecting ||
                (phase != Phase::Idle && phase != Phase::Online && phase != Phase::Retry)) {
                continue;
            }
            wifi_scan_config_t scan = {};
            scan.scan_type = WIFI_SCAN_TYPE_ACTIVE;
            scan.scan_time.active.min = 60;
            scan.scan_time.active.max = 120;
            scan.home_chan_dwell_time = 30;
            scan.coex_background_scan = true;
            ble::yieldRadio(true);
            esp_err_t ret = esp_wifi_scan_start(&scan, true);
            ble::yieldRadio(false);
            if (ret == ESP_ERR_WIFI_STATE && scan_retries++ < 3) {
                next_scan = esp_timer_get_time() + 350000;
                continue;
            }
            scan_pending = false;
            uint16_t count = DEFAULT_SCAN_LIST_SIZE;
            if (ret == ESP_OK) {
                ret = esp_wifi_scan_get_ap_records(&count, records);
            }
            if (ret != ESP_OK) {
                ESP_UTILS_LOGW("Wi-Fi scan: %s", esp_err_to_name(ret));
                continue;
            }
            ESP_UTILS_LOGI("Wi-Fi scan: %u APs", count);
            std::lock_guard<std::mutex> guard(self->snapshot_lock);
            self->scanned_ap_count = count;
            for (uint16_t i = 0; i < count; ++i) {
                auto &ap = self->scan_results[i];
                strlcpy(ap.ssid, (const char *)records[i].ssid, sizeof(ap.ssid));
                ap.channel = records[i].primary;
                ap.rssi = records[i].rssi;
            }
            self->scan_refresh_pending = true;
        }
    }

    // Load or create persisted page settings.
    bool WlanPage::loadNvsParam(void)
    {
        nvs_handle_t nvs_handle;
        esp_err_t err = nvs_open(NVS_STORAGE_NAMESPACE, NVS_READWRITE, &nvs_handle);
        if (err != ESP_OK) {
            ESP_LOGE("NVS", "Error (%s) opening NVS handle!", esp_err_to_name(err));
            return false;
        }

        for (auto& key_value : _nvs_param_map) {
            int32_t val = key_value.second;
            err = nvs_get_i32(nvs_handle, key_value.first.c_str(), &val);
            if (err == ESP_OK) {
                key_value.second = val;
                ESP_LOGI("NVS", "Load %s: %ld", key_value.first.c_str(), key_value.second);
            } else if (err == ESP_ERR_NVS_NOT_FOUND) {
                err = nvs_set_i32(nvs_handle, key_value.first.c_str(), val);
                if (err != ESP_OK) {
                    ESP_LOGE("NVS", "Error (%s) setting default for %s", esp_err_to_name(err), key_value.first.c_str());
                    nvs_close(nvs_handle);
                    return false;
                }
                ESP_LOGW("NVS", "Key %s not found, set default: %ld", key_value.first.c_str(), val);
            } else {
                ESP_LOGE("NVS", "Error (%s) reading key %s", esp_err_to_name(err), key_value.first.c_str());
                nvs_close(nvs_handle);
                return false;
            }
        }

        err = nvs_commit(nvs_handle);
        if (err != ESP_OK) {
            ESP_LOGE("NVS", "Error (%s) committing NVS changes", esp_err_to_name(err));
            nvs_close(nvs_handle);
            return false;
        }

        nvs_close(nvs_handle);
        return true;
    }

    bool WlanPage::setNvsParam(std::string key, int value)
    {
        nvs_handle_t nvs_handle;
        esp_err_t err = nvs_open(NVS_STORAGE_NAMESPACE, NVS_READWRITE, &nvs_handle);
        if (err != ESP_OK) {
            ESP_LOGE("NVS", "Error (%s) opening NVS handle!", esp_err_to_name(err));
            return false;
        }

        int32_t v = value;
        err = nvs_set_i32(nvs_handle, key.c_str(), v);
        if (err != ESP_OK) {
            ESP_LOGE("NVS", "Error (%s) setting %s", esp_err_to_name(err), key.c_str());
            nvs_close(nvs_handle);
            return false;
        }

        err = nvs_commit(nvs_handle);
        if (err != ESP_OK) {
            ESP_LOGE("NVS", "Error (%s) committing NVS changes", esp_err_to_name(err));
            nvs_close(nvs_handle);
            return false;
        }

        ESP_LOGI("NVS", "Set %s = %d", key.c_str(), value);
        nvs_close(nvs_handle);
        return true;
    }
} // namespace esp_brookesia::apps
