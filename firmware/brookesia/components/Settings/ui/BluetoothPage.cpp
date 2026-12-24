#include "BluetoothPage.hpp"
#include "BleCentral.hpp"
#include "../Settings.hpp"

#define ESP_UTILS_LOG_TAG "BS:BluetoothPage"
#include "esp_lib_utils.h"
#include "nvs.h"

#include <stdio.h>
#include <string.h>

namespace esp_brookesia::apps
{
    static constexpr int SETTINGS_PAGE_MARGIN = 40;
    static constexpr int SETTINGS_LIST_WIDTH = BSP_LCD_H_RES - SETTINGS_PAGE_MARGIN * 2;
    static constexpr int SETTINGS_LIST_HEIGHT = BSP_LCD_V_RES - 220;
    static constexpr int SETTINGS_ROW_HEIGHT = 88;

    static constexpr const char *NVS_NAMESPACE = "storage";
    static constexpr const char *NVS_KEY_ENABLED = "bt_en";

    BluetoothPage *BluetoothPage::_instance = nullptr;

    static void init_styles(BluetoothPage *page, lv_style_t *style_list, lv_style_t *style_row,
                            lv_style_t *style_row_pressed, lv_style_t *style_text, lv_style_t *style_back);

    static bool load_enabled()
    {
        nvs_handle_t handle;
        int32_t value = 0;
        if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
            nvs_get_i32(handle, NVS_KEY_ENABLED, &value);
            nvs_close(handle);
        }
        return value != 0;
    }

    static void save_enabled(bool on)
    {
        nvs_handle_t handle;
        esp_err_t ret = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
        if (ret == ESP_OK) {
            ret = nvs_set_i32(handle, NVS_KEY_ENABLED, on);
            if (ret == ESP_OK) {
                ret = nvs_commit(handle);
            }
            nvs_close(handle);
        }
        if (ret != ESP_OK) {
            ESP_UTILS_LOGW("Save Bluetooth switch failed: %s", esp_err_to_name(ret));
        }
    }

    static void set_visible(lv_obj_t *obj, bool visible)
    {
        if (!obj || lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN) != visible) {
            return;
        }
        if (visible) {
            lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        }
    }

    static bool same_device(const ble::Device &a, const ble::Device &b)
    {
        return memcmp(a.bda, b.bda, sizeof(a.bda)) == 0;
    }

    const char *BluetoothPage::displayName(const ble::Device &device)
    {
        return device.name[0] ? device.name : "Unknown device";
    }

    BluetoothPage *BluetoothPage::requestInstance(bool use_status_bar, bool use_navigation_bar)
    {
        if (_instance == nullptr) {
            _instance = new BluetoothPage(use_status_bar, use_navigation_bar);
        }
        return _instance;
    }

    BluetoothPage::BluetoothPage(bool use_status_bar, bool use_navigation_bar)
        : App("Bluetooth", nullptr, true, use_status_bar, use_navigation_bar)
    {
    }

    bool BluetoothPage::run()
    {
        ESP_UTILS_LOGI("BluetoothPage Run");
        enabled = load_enabled();
        showing_detail = false;
        shown_scan_id = ble::status().scan_id;
        if (!styles_ready) {
            init_styles(this, &style_list, &style_row, &style_row_pressed, &style_text, &style_back);
            styles_ready = true;
        }
        createUI();
        if (enabled) {
            ble::start();
        }
        refresh();
        ui_timer = lv_timer_create(ui_timer_cb, 100, this);
        return true;
    }

    bool BluetoothPage::back()
    {
        ESP_UTILS_LOGI("BluetoothPage Back");
        if (showing_detail) {
            leaveDetail();
            return true;
        }
        return notifyCoreClosed();
    }

    bool BluetoothPage::close()
    {
        ESP_UTILS_LOGI("BluetoothPage Close");
        ble::stopScan();
        showing_detail = false;
        if (ui_timer) {
            lv_timer_delete(ui_timer);
            ui_timer = nullptr;
        }
        if (list) {
            if (lv_obj_is_valid(list)) {
                lv_obj_del(list);
            }
            list = nullptr;
            peer_text = nullptr;
            peer_btn = nullptr;
            peer_state = nullptr;
            available_text = nullptr;
            scan_btn = nullptr;
            detail_state = nullptr;
            detail_action = nullptr;
            device_btns.clear();
            if (styles_ready) {
                lv_style_reset(&style_list);
                lv_style_reset(&style_row);
                lv_style_reset(&style_row_pressed);
                lv_style_reset(&style_text);
                lv_style_reset(&style_back);
                styles_ready = false;
            }
        }
        return true;
    }

    lv_obj_t *BluetoothPage::addText(const char *text)
    {
        lv_obj_t *obj = lv_list_add_text(list, text);
        lv_obj_add_style(obj, &style_text, 0);
        return obj;
    }

    lv_obj_t *BluetoothPage::addRow(const char *icon, const char *text)
    {
        lv_obj_t *obj = lv_list_add_btn(list, icon, text);
        lv_obj_add_style(obj, &style_row, 0);
        lv_obj_add_style(obj, &style_row_pressed, LV_STATE_PRESSED);
        return obj;
    }

    static void init_styles(BluetoothPage *page, lv_style_t *style_list, lv_style_t *style_row,
                            lv_style_t *style_row_pressed, lv_style_t *style_text, lv_style_t *style_back)
    {
        (void)page;
        lv_style_init(style_list);
        lv_style_set_pad_all(style_list, 5);
        lv_style_set_pad_row(style_list, 2);
        lv_style_set_border_width(style_list, 0);
        lv_style_set_radius(style_list, 10);
        lv_style_set_bg_color(style_list, lv_color_hex(0x000000));
        lv_style_set_bg_opa(style_list, LV_OPA_COVER);

        lv_style_init(style_row);
        lv_style_set_height(style_row, 88);
        lv_style_set_pad_all(style_row, 16);
        lv_style_set_radius(style_row, 8);
        lv_style_set_bg_color(style_row, lv_color_hex(0x38393A));
        lv_style_set_text_font(style_row, &lv_font_montserrat_30);
        lv_style_set_text_color(style_row, lv_color_hex(0xFFFFFF));
        lv_style_set_border_width(style_row, 1);
        lv_style_set_border_side(style_row, LV_BORDER_SIDE_BOTTOM);
        lv_style_set_border_color(style_row, lv_color_hex(0x505050));

        lv_style_init(style_row_pressed);
        lv_style_set_bg_color(style_row_pressed, lv_color_hex(0x505050));

        lv_style_init(style_text);
        lv_style_set_text_font(style_text, &lv_font_montserrat_30);
        lv_style_set_text_color(style_text, lv_color_hex(0xFFFFFF));
        lv_style_set_bg_color(style_text, lv_color_hex(0x000000));
        lv_style_set_bg_opa(style_text, LV_OPA_COVER);
        lv_style_set_pad_all(style_text, 10);
        lv_style_set_pad_bottom(style_text, 5);

        lv_style_init(style_back);
        lv_style_set_text_font(style_back, &lv_font_montserrat_30);
        lv_style_set_text_color(style_back, lv_color_hex(0x00BFFF));
        lv_style_set_bg_color(style_back, lv_color_hex(0x38393A));
        lv_style_set_bg_opa(style_back, LV_OPA_COVER);
        lv_style_set_pad_all(style_back, 10);
    }

    void BluetoothPage::createUI()
    {
        lv_obj_clean(lv_scr_act());
        lv_obj_set_scroll_dir(lv_scr_act(), LV_DIR_NONE);
        lv_obj_scroll_to(lv_scr_act(), 0, 0, LV_ANIM_OFF);

        lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, LV_PART_MAIN);

        list = lv_list_create(lv_scr_act());
        lv_obj_add_style(list, &style_list, 0);
        lv_obj_set_size(list, SETTINGS_LIST_WIDTH, SETTINGS_LIST_HEIGHT);
        lv_obj_center(list);
        lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);

        lv_obj_t *back_btn = lv_list_add_btn(list, LV_SYMBOL_LEFT, "back");
        lv_obj_add_style(back_btn, &style_back, 0);
        lv_obj_add_event_cb(back_btn, [](lv_event_t *e) {
            (void)e;
            lv_async_call([](void *param) {
                (void)param;
                Settings::requestInstance(true, false)->run();
            }, nullptr);
        }, LV_EVENT_CLICKED, nullptr);

        addText("Status");
        lv_obj_t *switch_row = lv_list_add_btn(list, nullptr, "Bluetooth");
        lv_obj_add_style(switch_row, &style_row, 0);
        lv_obj_t *bt_switch = lv_switch_create(switch_row);
        if (enabled) {
            lv_obj_add_state(bt_switch, LV_STATE_CHECKED);
        }
        lv_obj_add_event_cb(bt_switch, switch_cb, LV_EVENT_VALUE_CHANGED, this);
        lv_obj_add_state(switch_row, LV_STATE_DISABLED);

        peer_text = addText("Connected Device");
        peer_btn = addRow(nullptr, "");
        peer_state = lv_label_create(peer_btn);
        lv_label_set_text(peer_state, "");
        lv_obj_add_event_cb(peer_btn, peer_cb, LV_EVENT_SHORT_CLICKED, this);

        available_text = addText("Available Devices");
        scan_btn = addRow(LV_SYMBOL_REFRESH, "");
        lv_obj_add_event_cb(scan_btn, scan_cb, LV_EVENT_SHORT_CLICKED, this);
        showing_detail = false;
        detail_state = nullptr;
        detail_action = nullptr;
    }

    void BluetoothPage::createDetailUI()
    {
        lv_obj_clean(lv_scr_act());
        lv_obj_set_scroll_dir(lv_scr_act(), LV_DIR_NONE);
        lv_obj_scroll_to(lv_scr_act(), 0, 0, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, LV_PART_MAIN);

        list = lv_list_create(lv_scr_act());
        lv_obj_add_style(list, &style_list, 0);
        lv_obj_set_size(list, SETTINGS_LIST_WIDTH, SETTINGS_LIST_HEIGHT);
        lv_obj_center(list);
        lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);

        lv_obj_t *back_btn = lv_list_add_btn(list, LV_SYMBOL_LEFT, "back");
        lv_obj_add_style(back_btn, &style_back, 0);
        lv_obj_add_event_cb(back_btn, [](lv_event_t *e) {
            BluetoothPage *self = static_cast<BluetoothPage *>(lv_event_get_user_data(e));
            lv_async_call([](void *param) {
                static_cast<BluetoothPage *>(param)->leaveDetail();
            }, self);
        }, LV_EVENT_CLICKED, this);

        addText("Device");
        addRow(nullptr, displayName(selected));

        char line[48];
        snprintf(line, sizeof(line), "%02X:%02X:%02X:%02X:%02X:%02X",
                 selected.bda[0], selected.bda[1], selected.bda[2],
                 selected.bda[3], selected.bda[4], selected.bda[5]);
        addText("Address");
        lv_obj_t *addr = addRow(nullptr, line);
        lv_obj_remove_flag(addr, LV_OBJ_FLAG_CLICKABLE);

        snprintf(line, sizeof(line), "%d dBm", selected.rssi);
        addText("Signal");
        lv_obj_t *rssi = addRow(nullptr, line);
        lv_obj_remove_flag(rssi, LV_OBJ_FLAG_CLICKABLE);

        addText("Address type");
        lv_obj_t *type = addRow(nullptr, selected.addr_type == 0 ? "Public" : "Random");
        lv_obj_remove_flag(type, LV_OBJ_FLAG_CLICKABLE);

        addText("Status");
        detail_state = addRow(nullptr, "Not connected");
        lv_obj_remove_flag(detail_state, LV_OBJ_FLAG_CLICKABLE);

        detail_action = addRow(nullptr, "Connect");
        lv_obj_add_event_cb(detail_action, action_cb, LV_EVENT_SHORT_CLICKED, this);

        peer_text = peer_btn = peer_state = available_text = scan_btn = nullptr;
        device_btns.clear();
        showing_detail = true;
        refreshDetail();
    }

    void BluetoothPage::clearDevices()
    {
        for (lv_obj_t *btn : device_btns) {
            lv_obj_del(btn);
        }
        device_btns.clear();
    }

    void BluetoothPage::refreshDetail()
    {
        if (!showing_detail || !detail_state || !detail_action) {
            return;
        }
        const ble::Status st = ble::status();
        const bool this_peer = same_device(st.peer, selected);
        if (!selected.connectable) {
            for (size_t i = 0; i < st.device_count; ++i) {
                ble::Device latest;
                if (ble::getDevice(i, latest) && same_device(selected, latest) &&
                    selected.addr_type == latest.addr_type && latest.connectable) {
                    selected = latest;
                    break;
                }
            }
        }
        const bool can_act = selected.connectable || (this_peer && st.link != ble::Link::None);
        set_visible(detail_action, can_act);
        const char *state = "Not connected";
        const char *action = "Connect";
        if (this_peer && st.link == ble::Link::Connected) {
            state = "Connected";
            action = "Disconnect";
        } else if (this_peer && st.link == ble::Link::Connecting) {
            state = "Connecting...";
            action = "Cancel";
        } else if (!can_act) {
            state = "Broadcast only (not connectable)";
        } else if (this_peer && st.connect_failed) {
            state = "Failed";
            action = "Connect";
        }
        const char *old = lv_list_get_button_text(list, detail_state);
        if (!old || strcmp(old, state) != 0) {
            lv_list_set_button_text(list, detail_state, state);
        }
        old = lv_list_get_button_text(list, detail_action);
        if (!old || strcmp(old, action) != 0) {
            lv_list_set_button_text(list, detail_action, action);
        }
    }

    void BluetoothPage::refresh()
    {
        if (showing_detail) {
            refreshDetail();
            return;
        }
        if (!list || !scan_btn) {
            return;
        }
        const ble::Status st = ble::status();
        auto set_row_text = [this](lv_obj_t *row, const char *text) {
            const char *old = lv_list_get_button_text(list, row);
            if (!old || strcmp(old, text) != 0) {
                lv_list_set_button_text(list, row, text);
            }
        };

        const bool show_peer = enabled && (st.link != ble::Link::None || st.connect_failed);
        if (show_peer) {
            const char *state = st.link == ble::Link::Connected ? LV_SYMBOL_OK :
                                st.link == ble::Link::Connecting ? "Connecting..." : "Failed";
            set_row_text(peer_btn, displayName(st.peer));
            if (strcmp(lv_label_get_text(peer_state), state) != 0) {
                lv_label_set_text(peer_state, state);
            }
        }
        set_visible(peer_text, show_peer);
        set_visible(peer_btn, show_peer);
        set_visible(available_text, enabled);
        set_visible(scan_btn, enabled);

        if (st.scan_id != shown_scan_id || !enabled) {
            clearDevices();
            shown_scan_id = st.scan_id;
        }
        if (!enabled) {
            return;
        }

        const char *scan_text = "Scan again";
        if (st.stack == ble::Stack::Failed) {
            scan_text = "Bluetooth unavailable, tap to retry";
        } else if (st.stack != ble::Stack::Ready) {
            scan_text = "Starting...";
        } else if (st.scanning) {
            scan_text = "Scanning...";
        } else if (st.device_count == 0) {
            scan_text = "No devices found, tap to scan";
        }
        set_row_text(scan_btn, scan_text);

        for (size_t i = device_btns.size(); i < st.device_count; i++) {
            ble::Device device;
            if (!ble::getDevice(i, device)) {
                break;
            }
            lv_obj_t *btn = addRow(nullptr, displayName(device));
            lv_obj_t *rssi = lv_label_create(btn);
            lv_label_set_text_fmt(rssi, "%d dBm", device.rssi);
            lv_obj_set_style_text_color(rssi, lv_color_hex(0xAAAAAA), 0);
            lv_obj_set_user_data(btn, reinterpret_cast<void *>(i));
            lv_obj_add_event_cb(btn, device_cb, LV_EVENT_SHORT_CLICKED, this);
            device_btns.push_back(btn);
        }
        for (size_t i = 0; i < device_btns.size(); i++) {
            ble::Device device;
            if (!ble::getDevice(i, device)) {
                break;
            }
            const char *old = lv_list_get_button_text(list, device_btns[i]);
            const char *name = displayName(device);
            if (!old || strcmp(old, name) != 0) {
                lv_list_set_button_text(list, device_btns[i], name);
            }
        }
    }

    void BluetoothPage::setEnabled(bool on)
    {
        enabled = on;
        save_enabled(on);
        if (on) {
            ble::start();
        } else {
            ble::stop();
        }
        refresh();
    }

    void BluetoothPage::openDetail(const ble::Device &device)
    {
        selected = device;
        createDetailUI();
    }

    void BluetoothPage::leaveDetail()
    {
        if (list) {
            if (lv_obj_is_valid(list)) {
                lv_obj_del(list);
            }
            list = nullptr;
        }
        createUI();
        if (enabled) {
            ble::start();
        }
        refresh();
    }

    void BluetoothPage::ui_timer_cb(lv_timer_t *timer)
    {
        BluetoothPage *self = static_cast<BluetoothPage *>(lv_timer_get_user_data(timer));
        ble::poll();
        self->refresh();
    }

    void BluetoothPage::switch_cb(lv_event_t *e)
    {
        BluetoothPage *self = static_cast<BluetoothPage *>(lv_event_get_user_data(e));
        lv_obj_t *sw = static_cast<lv_obj_t *>(lv_event_get_target(e));
        self->setEnabled(lv_obj_has_state(sw, LV_STATE_CHECKED));
    }

    void BluetoothPage::peer_cb(lv_event_t *e)
    {
        BluetoothPage *self = static_cast<BluetoothPage *>(lv_event_get_user_data(e));
        const ble::Status st = ble::status();
        if (st.link != ble::Link::None || st.connect_failed) {
            self->openDetail(st.peer);
        }
    }

    void BluetoothPage::scan_cb(lv_event_t *e)
    {
        (void)e;
        ble::start();
    }

    void BluetoothPage::device_cb(lv_event_t *e)
    {
        BluetoothPage *self = static_cast<BluetoothPage *>(lv_event_get_user_data(e));
        lv_obj_t *btn = static_cast<lv_obj_t *>(lv_event_get_current_target(e));
        ble::Device device;
        if (ble::status().scan_id == self->shown_scan_id &&
            ble::getDevice(reinterpret_cast<size_t>(lv_obj_get_user_data(btn)), device)) {
            self->openDetail(device);
        }
    }

    void BluetoothPage::action_cb(lv_event_t *e)
    {
        BluetoothPage *self = static_cast<BluetoothPage *>(lv_event_get_user_data(e));
        const ble::Status st = ble::status();
        const bool this_peer = same_device(st.peer, self->selected);
        if (this_peer && st.link != ble::Link::None) {
            ble::disconnect();
        } else {
            ESP_UTILS_LOGI("Connect to %s", displayName(self->selected));
            ble::connect(self->selected);
        }
        self->refreshDetail();
    }
} // namespace esp_brookesia::apps
