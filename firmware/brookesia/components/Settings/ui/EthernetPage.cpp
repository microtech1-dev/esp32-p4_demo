#include "EthernetPage.hpp"
#include "../NetEth.h"
#include "../Settings.hpp"

#define ESP_UTILS_LOG_TAG "BS:EthernetPage"
#include "esp_lib_utils.h"

#include <string.h>

namespace esp_brookesia::apps {

static constexpr int SETTINGS_PAGE_MARGIN = 40;
static constexpr int SETTINGS_LIST_WIDTH = BSP_LCD_H_RES - SETTINGS_PAGE_MARGIN * 2;
static constexpr int SETTINGS_LIST_HEIGHT = BSP_LCD_V_RES - 220;
static constexpr int SETTINGS_ROW_HEIGHT = 88;

EthernetPage *EthernetPage::_instance = nullptr;

EthernetPage *EthernetPage::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (!_instance) {
        _instance = new EthernetPage(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

EthernetPage::EthernetPage(bool use_status_bar, bool use_navigation_bar)
    : App("Ethernet", nullptr, true, use_status_bar, use_navigation_bar)
{
}

bool EthernetPage::run()
{
    ESP_UTILS_LOGI("EthernetPage Run");
    lv_obj_clean(lv_scr_act());
    lv_obj_set_scroll_dir(lv_scr_act(), LV_DIR_NONE);
    lv_obj_scroll_to(lv_scr_act(), 0, 0, LV_ANIM_OFF);

    lv_style_init(&style_list);
    lv_style_set_pad_all(&style_list, 5);
    lv_style_set_pad_row(&style_list, 2);
    lv_style_set_border_width(&style_list, 0);
    lv_style_set_radius(&style_list, 10);
    lv_style_set_bg_color(&style_list, lv_color_hex(0x000000));
    lv_style_set_bg_opa(&style_list, LV_OPA_COVER);

    lv_style_init(&style_row);
    lv_style_set_height(&style_row, SETTINGS_ROW_HEIGHT);
    lv_style_set_pad_all(&style_row, 16);
    lv_style_set_radius(&style_row, 8);
    lv_style_set_bg_color(&style_row, lv_color_hex(0x38393A));
    lv_style_set_text_font(&style_row, &lv_font_montserrat_30);
    lv_style_set_text_color(&style_row, lv_color_hex(0xFFFFFF));

    lv_style_init(&style_text);
    lv_style_set_text_font(&style_text, &lv_font_montserrat_30);
    lv_style_set_text_color(&style_text, lv_color_hex(0xFFFFFF));
    lv_style_set_bg_color(&style_text, lv_color_hex(0x000000));
    lv_style_set_bg_opa(&style_text, LV_OPA_COVER);
    lv_style_set_pad_all(&style_text, 10);

    lv_style_init(&style_back);
    lv_style_set_text_font(&style_back, &lv_font_montserrat_30);
    lv_style_set_text_color(&style_back, lv_color_hex(0x00BFFF));
    lv_style_set_bg_color(&style_back, lv_color_hex(0x38393A));
    lv_style_set_bg_opa(&style_back, LV_OPA_COVER);
    lv_style_set_pad_all(&style_back, 10);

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

    status_row = addInfo("Status");
    speed_row = addInfo("Speed");
    ip_row = addInfo("IP");
    mask_row = addInfo("Mask");
    gw_row = addInfo("Gateway");
    dns_row = addInfo("DNS");
    mac_row = addInfo("MAC");
    refresh();
    timer = lv_timer_create(timer_cb, 500, this);
    return true;
}

bool EthernetPage::back()
{
    return notifyCoreClosed();
}

bool EthernetPage::close()
{
    if (timer) {
        lv_timer_delete(timer);
        timer = nullptr;
    }
    if (list) {
        if (lv_obj_is_valid(list)) {
            lv_obj_del(list);
        }
        list = nullptr;
        status_row = speed_row = ip_row = mask_row = gw_row = dns_row = mac_row = nullptr;
        lv_style_reset(&style_list);
        lv_style_reset(&style_row);
        lv_style_reset(&style_text);
        lv_style_reset(&style_back);
    }
    return true;
}

lv_obj_t *EthernetPage::addInfo(const char *title)
{
    lv_obj_t *caption = lv_list_add_text(list, title);
    lv_obj_add_style(caption, &style_text, 0);
    lv_obj_t *row = lv_list_add_btn(list, nullptr, "-");
    lv_obj_add_style(row, &style_row, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
    return row;
}

void EthernetPage::refresh()
{
    char line[32];
    auto set = [this](lv_obj_t *row, const char *text) {
        const char *old = lv_list_get_button_text(list, row);
        if (!old || strcmp(old, text) != 0) {
            lv_list_set_button_text(list, row, text);
        }
    };
    if (!net_eth_link_up()) {
        set(status_row, "Down");
    } else if (!net_eth_got_ip()) {
        set(status_row, "Link up, DHCP...");
    } else {
        set(status_row, "Connected");
    }
    net_eth_get_speed(line, sizeof(line));
    set(speed_row, line[0] ? line : "-");
    net_eth_get_ip(line, sizeof(line));
    set(ip_row, line);
    net_eth_get_mask(line, sizeof(line));
    set(mask_row, line);
    net_eth_get_gw(line, sizeof(line));
    set(gw_row, line);
    net_eth_get_dns(line, sizeof(line));
    set(dns_row, line);
    net_eth_get_mac(line, sizeof(line));
    set(mac_row, line);
}

void EthernetPage::timer_cb(lv_timer_t *timer)
{
    EthernetPage *self = static_cast<EthernetPage *>(lv_timer_get_user_data(timer));
    self->refresh();
}

} // namespace esp_brookesia::apps
