#pragma once

#include "esp_brookesia.hpp"
#include "BleCentral.hpp"
#include "lvgl.h"
#include <vector>

namespace esp_brookesia::apps {

/** Bluetooth settings: switch, scan list, and a device detail page. */
class BluetoothPage : public systems::phone::App {
public:
    static BluetoothPage *requestInstance(bool use_status_bar = true, bool use_navigation_bar = false);

    BluetoothPage(bool use_status_bar, bool use_navigation_bar);
    virtual ~BluetoothPage() = default;

    bool run() override;
    bool back() override;
    bool close() override;

private:
    static BluetoothPage *_instance;

    lv_obj_t *list = nullptr;
    lv_obj_t *peer_text = nullptr;
    lv_obj_t *peer_btn = nullptr;
    lv_obj_t *peer_state = nullptr;
    lv_obj_t *available_text = nullptr;
    lv_obj_t *scan_btn = nullptr;
    lv_obj_t *detail_state = nullptr;
    lv_obj_t *detail_action = nullptr;
    std::vector<lv_obj_t *> device_btns;
    lv_timer_t *ui_timer = nullptr;

    lv_style_t style_list;
    lv_style_t style_row;
    lv_style_t style_row_pressed;
    lv_style_t style_text;
    lv_style_t style_back;

    bool enabled = false;
    bool showing_detail = false;
    bool styles_ready = false;
    uint32_t shown_scan_id = 0;
    ble::Device selected = {};

    void createUI();
    void createDetailUI();
    void refresh();
    void refreshDetail();
    void clearDevices();
    void setEnabled(bool on);
    void openDetail(const ble::Device &device);
    void leaveDetail();
    lv_obj_t *addText(const char *text);
    lv_obj_t *addRow(const char *icon, const char *text);
    static const char *displayName(const ble::Device &device);

    static void ui_timer_cb(lv_timer_t *timer);
    static void switch_cb(lv_event_t *e);
    static void peer_cb(lv_event_t *e);
    static void scan_cb(lv_event_t *e);
    static void device_cb(lv_event_t *e);
    static void action_cb(lv_event_t *e);
};

} // namespace esp_brookesia::apps
