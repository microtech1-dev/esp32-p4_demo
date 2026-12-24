#pragma once

#include "esp_brookesia.hpp"
#include "lvgl.h"

namespace esp_brookesia::apps {
class Settings;
}

namespace esp_brookesia::apps {

class EthernetPage : public systems::phone::App {
public:
    static EthernetPage *requestInstance(bool use_status_bar = true, bool use_navigation_bar = false);

    EthernetPage(bool use_status_bar, bool use_navigation_bar);
    ~EthernetPage() override = default;

    bool run() override;
    bool back() override;
    bool close() override;

private:
    static EthernetPage *_instance;
    lv_obj_t *list = nullptr;
    lv_obj_t *status_row = nullptr;
    lv_obj_t *speed_row = nullptr;
    lv_obj_t *ip_row = nullptr;
    lv_obj_t *mask_row = nullptr;
    lv_obj_t *gw_row = nullptr;
    lv_obj_t *dns_row = nullptr;
    lv_obj_t *mac_row = nullptr;
    lv_timer_t *timer = nullptr;
    lv_style_t style_list;
    lv_style_t style_row;
    lv_style_t style_text;
    lv_style_t style_back;

    void refresh();
    lv_obj_t *addInfo(const char *title);
    static void timer_cb(lv_timer_t *timer);
};

} // namespace esp_brookesia::apps
