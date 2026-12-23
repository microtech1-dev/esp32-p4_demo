/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Android-style launcher. App pages never cover the navigation bar.
 */

#include "ui_home.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "audio_hp.h"
#include "audio_mic.h"
#include "audio_spk.h"
#include "board_pins.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_sntp.h"
#include "esp_system.h"
#include "ili9881c_f070a62.h"
#include "lvgl.h"
#include "net_bt.h"
#include "net_eth.h"
#include "net_wifi.h"
#include "sd_card.h"
#include "usb_ports.h"

/* One RGB565 color. A vertical gradient bands into wavy stripes at 16-bit. */
#define COL_WALLPAPER        0x0D47A1
#define COL_NAV_BG           0x101418
#define COL_PAGE_BG          0x121212
#define COL_CARD_BG          0x1E1E1E
#define COL_TEXT             0xFFFFFF
#define COL_TEXT_DIM         0xE3EAF2

#define STATUS_H             56
#define NAV_H                72
#define TITLE_H              88
#define ICON_SZ              84
#define ICON_RADIUS          22

typedef enum {
    APP_ETH = 0,
    APP_WIFI,
    APP_BT,
    APP_USB,
    APP_FILES,
    APP_SPK,
    APP_MIC,
    APP_HP,
    APP_SETTINGS,
    APP_DISPLAY,
    APP_SYSTEM,
    APP_COUNT
} app_id_t;

typedef struct {
    const char *symbol;
    const char *name;
    uint32_t color;
    app_id_t id;
} app_info_t;

static const app_info_t s_apps[] = {
    {LV_SYMBOL_UPLOAD,    "Ethernet",  0x1E88E5, APP_ETH},
    {LV_SYMBOL_WIFI,      "Wi-Fi",     0x039BE5, APP_WIFI},
    {LV_SYMBOL_BLUETOOTH, "Bluetooth", 0x1E88E5, APP_BT},
    {LV_SYMBOL_USB,       "USB",       0x43A047, APP_USB},
    {LV_SYMBOL_DIRECTORY, "Files",     0xFB8C00, APP_FILES},
    {LV_SYMBOL_AUDIO,     "Speaker",   0xE53935, APP_SPK},
    {LV_SYMBOL_VOLUME_MAX,"Mic",       0x8E24AA, APP_MIC},
    {LV_SYMBOL_VOLUME_MID,"Headset",   0x00897B, APP_HP},
    {LV_SYMBOL_SETTINGS,  "Settings",  0x607D8B, APP_SETTINGS},
    {LV_SYMBOL_IMAGE,     "Display",   0x5E35B1, APP_DISPLAY},
    {LV_SYMBOL_BARS,      "System",    0x00ACC1, APP_SYSTEM},
};

static const char *TAG = "ui_home";

static lv_obj_t *s_clock_label;
static lv_obj_t *s_date_label;
static lv_obj_t *s_status;
static lv_obj_t *s_status_time;
static lv_obj_t *s_icon_wifi;
static lv_obj_t *s_icon_eth;
static lv_obj_t *s_icon_bt;
static lv_obj_t *s_nav;
static lv_obj_t *s_home_root;
static lv_obj_t *s_page;
static lv_obj_t *s_page_body;
static lv_obj_t *s_page_bar;
static lv_obj_t *s_page_title;
static app_id_t s_page_id = APP_COUNT;
static uint32_t s_seconds;
static bool s_sntp_started;
static uint32_t s_sntp_wait_seconds;
static bool s_logged_net;
static volatile bool s_time_valid;
static lv_obj_t *s_eth_status;
static lv_obj_t *s_eth_speed;
static lv_obj_t *s_eth_rx;
static lv_obj_t *s_eth_tx;
static lv_obj_t *s_eth_ip;
static lv_obj_t *s_eth_mask;
static lv_obj_t *s_eth_gw;
static lv_obj_t *s_eth_dns;
static lv_obj_t *s_sd_status;
static lv_obj_t *s_wifi_status;
static lv_obj_t *s_wifi_mac;
static lv_obj_t *s_wifi_ip;
static lv_obj_t *s_wifi_count;
static lv_obj_t *s_wifi_rows[NET_WIFI_MAX];
static lv_obj_t *s_bt_mac;
static lv_obj_t *s_bt_status;
static lv_obj_t *s_bt_info;
static lv_obj_t *s_bt_count;
static lv_obj_t *s_bt_rows[NET_BT_MAX];
static lv_obj_t *s_usb_status;
static lv_obj_t *s_usb_info;
static lv_obj_t *s_usb_files;
static lv_obj_t *s_files_usb;
static lv_obj_t *s_files_usb_list;

static void show_home(void);
static void open_app(app_id_t id);

static void fill_eth_page(lv_obj_t *body);
static void fill_wifi_page(lv_obj_t *body);
static void fill_bt_page(lv_obj_t *body);
static void fill_spk_page(lv_obj_t *body);
static void fill_mic_page(lv_obj_t *body);
static void fill_hp_page(lv_obj_t *body);
static void fill_usb_page(lv_obj_t *body);
static void refresh_usb_live(void);
static void refresh_files_live(void);
static void fill_settings_page(lv_obj_t *body);
static void fill_files_page(lv_obj_t *body);
static void fill_display_page(lv_obj_t *body);
static void fill_system_page(lv_obj_t *body);

static lv_obj_t *make_card(lv_obj_t *parent, const char *title)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_width(card, 720);
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 8, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = lv_label_create(card);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_color(t, lv_color_hex(0x90CAF9), 0);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_16, 0);
    return card;
}

static void fmt_wifi_row(char *dst, size_t dst_len, int idx, const net_wifi_ap_t *ap)
{
    const char *mark = (strcmp(ap->ssid, BOARD_WIFI_SSID) == 0) ? "  *" : "";
    snprintf(dst, dst_len, "%d  %.20s  %ddBm  ch%d  %s%s",
             idx + 1, ap->ssid, ap->rssi, ap->channel,
             ap->secure ? "secure" : "open", mark);
}

static void fmt_bt_row(char *dst, size_t dst_len, int idx, const net_bt_dev_t *dev)
{
    const char *mark = (strcasecmp(dev->name, BOARD_BT_TARGET_NAME) == 0) ? "  *" : "";
    snprintf(dst, dst_len, "%d  %.16s  %.17s  %ddBm  %s%s",
             idx + 1, dev->name, dev->addr, dev->rssi,
             dev->classic ? "classic" : "BLE", mark);
}

static lv_obj_t *add_kv(lv_obj_t *card, const char *text)
{
    lv_obj_t *l = lv_label_create(card);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, 680);
    return l;
}

static void set_label(lv_obj_t *lab, const char *text)
{
    if (lab == NULL || text == NULL) {
        return;
    }
    const char *cur = lv_label_get_text(lab);
    if (cur != NULL && strcmp(cur, text) == 0) {
        return;
    }
    lv_label_set_text(lab, text);
}

static void clear_live_labels(void)
{
    s_eth_status = s_eth_speed = s_eth_rx = s_eth_tx = NULL;
    s_eth_ip = s_eth_mask = s_eth_gw = s_eth_dns = NULL;
    s_sd_status = NULL;
    s_wifi_status = s_wifi_mac = s_wifi_ip = s_wifi_count = NULL;
    s_bt_mac = s_bt_status = s_bt_info = s_bt_count = NULL;
    memset(s_wifi_rows, 0, sizeof(s_wifi_rows));
    memset(s_bt_rows, 0, sizeof(s_bt_rows));
    s_usb_status = s_usb_info = s_usb_files = NULL;
    s_files_usb = s_files_usb_list = NULL;
}

static void show_home(void)
{
    if (s_home_root) {
        lv_obj_remove_flag(s_home_root, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_page) {
        lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);
        if (s_page_body) {
            lv_obj_clean(s_page_body);
        }
    }
    s_page_id = APP_COUNT;
    clear_live_labels();
}

static void home_clicked(lv_event_t *e)
{
    (void)e;
    show_home();
}

static void back_clicked(lv_event_t *e)
{
    (void)e;
    show_home();
}

static void app_clicked(lv_event_t *e)
{
    const app_info_t *app = lv_event_get_user_data(e);
    if (app) {
        open_app(app->id);
    }
}

static lv_obj_t *open_page_shell(const app_info_t *app)
{
    s_page_id = app->id;
    clear_live_labels();
    if (s_page == NULL) {
        s_page = lv_obj_create(lv_screen_active());
        lv_obj_add_flag(s_page, LV_OBJ_FLAG_FLOATING);
        lv_obj_set_size(s_page, BOARD_LCD_H_RES, BOARD_LCD_V_RES - NAV_H);
        lv_obj_set_pos(s_page, 0, 0);
        lv_obj_set_style_radius(s_page, 0, 0);
        lv_obj_set_style_bg_opa(s_page, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s_page, lv_color_hex(COL_PAGE_BG), 0);
        lv_obj_set_style_border_width(s_page, 0, 0);
        lv_obj_set_style_pad_all(s_page, 0, 0);
        lv_obj_set_flex_flow(s_page, LV_FLEX_FLOW_COLUMN);
        lv_obj_remove_flag(s_page, LV_OBJ_FLAG_SCROLLABLE);

        s_page_bar = lv_obj_create(s_page);
        lv_obj_set_size(s_page_bar, LV_PCT(100), TITLE_H);
        lv_obj_set_style_radius(s_page_bar, 0, 0);
        lv_obj_set_style_bg_opa(s_page_bar, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_page_bar, 0, 0);
        lv_obj_set_style_pad_hor(s_page_bar, 16, 0);
        lv_obj_remove_flag(s_page_bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(s_page_bar, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(s_page_bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(s_page_bar, 12, 0);

        lv_obj_t *back = lv_obj_create(s_page_bar);
        lv_obj_set_size(back, 72, 72);
        lv_obj_set_style_radius(back, 36, 0);
        lv_obj_set_style_bg_opa(back, LV_OPA_20, 0);
        lv_obj_set_style_bg_color(back, lv_color_white(), 0);
        lv_obj_set_style_border_width(back, 0, 0);
        lv_obj_set_style_pad_all(back, 0, 0);
        lv_obj_remove_flag(back, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(back, back_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *back_lbl = lv_label_create(back);
        lv_label_set_text(back_lbl, LV_SYMBOL_LEFT);
        lv_obj_set_style_text_color(back_lbl, lv_color_white(), 0);
        lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_28, 0);
        lv_obj_add_flag(back_lbl, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_center(back_lbl);

        s_page_title = lv_label_create(s_page_bar);
        lv_obj_set_style_text_color(s_page_title, lv_color_white(), 0);
        lv_obj_set_style_text_font(s_page_title, &lv_font_montserrat_28, 0);

        s_page_body = lv_obj_create(s_page);
        lv_obj_set_width(s_page_body, LV_PCT(100));
        lv_obj_set_flex_grow(s_page_body, 1);
        lv_obj_set_style_bg_opa(s_page_body, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(s_page_body, 0, 0);
        lv_obj_set_style_pad_all(s_page_body, 24, 0);
        lv_obj_set_flex_flow(s_page_body, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(s_page_body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
        lv_obj_set_style_pad_row(s_page_body, 16, 0);
    } else {
        if (s_page_body) {
            lv_obj_clean(s_page_body);
        }
        lv_obj_remove_flag(s_page, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_page_bar) {
        lv_obj_set_style_bg_color(s_page_bar, lv_color_hex(app->color), 0);
    }
    if (s_page_title) {
        lv_label_set_text(s_page_title, app->name);
    }
    if (s_home_root) {
        lv_obj_add_flag(s_home_root, LV_OBJ_FLAG_HIDDEN);
    }
    return s_page_body;
}

static void fill_eth_page(lv_obj_t *body)
{
    char line[80];
    lv_obj_t *card = make_card(body, "Link");
    char ip[16], mask[16], gw[16], dns[16], mac[24], speed[16];
    net_eth_get_ip(ip, sizeof(ip));
    net_eth_get_mask(mask, sizeof(mask));
    net_eth_get_gw(gw, sizeof(gw));
    net_eth_get_dns(dns, sizeof(dns));
    net_eth_get_mac(mac, sizeof(mac));
    net_eth_get_speed(speed, sizeof(speed));
    snprintf(line, sizeof(line), "Status   %s", net_eth_link_up() ? "UP" : "DOWN");
    s_eth_status = add_kv(card, line);
    snprintf(line, sizeof(line), "Speed    %s", speed);
    s_eth_speed = add_kv(card, line);
    snprintf(line, sizeof(line), "MAC      %s", mac);
    add_kv(card, line);
    snprintf(line, sizeof(line), "RX       %lu frames", (unsigned long)net_eth_rx_frames());
    s_eth_rx = add_kv(card, line);
    snprintf(line, sizeof(line), "TX       %lu frames", (unsigned long)net_eth_tx_frames());
    s_eth_tx = add_kv(card, line);

    card = make_card(body, "IPv4 (DHCP)");
    snprintf(line, sizeof(line), "Address  %s", ip);
    s_eth_ip = add_kv(card, line);
    snprintf(line, sizeof(line), "Mask     %s", mask);
    s_eth_mask = add_kv(card, line);
    snprintf(line, sizeof(line), "Gateway  %s", gw);
    s_eth_gw = add_kv(card, line);
    snprintf(line, sizeof(line), "DNS      %s", dns);
    s_eth_dns = add_kv(card, line);
    add_kv(card, "MDC31 MDIO52 RST51 CLK50 TXEN49 TXD34/35 RXD29/30 CRS28");
}

static lv_obj_t *make_action(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *user)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, 280, 64);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *l = lv_label_create(btn);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
    lv_obj_center(l);
    return btn;
}

static void spk_clicked(lv_event_t *e)
{
    (void)e;
    audio_spk_play();
}

static void hp_clicked(lv_event_t *e)
{
    (void)e;
    audio_hp_play();
}

static void mic_clicked(lv_event_t *e)
{
    (void)e;
    audio_mic_record();
}

static void fill_spk_page(lv_obj_t *body)
{
    lv_obj_t *card = make_card(body, "Speaker");
    add_kv(card, "Plays sample-3s.wav");
    add_kv(card, "Jack in: GPIO53 high, speaker+headphone");
    char st[64];
    audio_spk_status(st, sizeof(st));
    add_kv(card, st);
    make_action(card, "Play", spk_clicked, NULL);
}

static void fill_hp_page(lv_obj_t *body)
{
    lv_obj_t *card = make_card(body, "Headphone");
    add_kv(card, "Plays sample-3s.wav");
    add_kv(card, "Jack out: GPIO53 low. Jack in: both play");
    char st[64];
    audio_hp_status(st, sizeof(st));
    add_kv(card, st);
    make_action(card, "Play", hp_clicked, NULL);
}

static void fill_mic_page(lv_obj_t *body)
{
    lv_obj_t *card = make_card(body, "Microphone");
    add_kv(card, "MIC-3729 analog  to  ES8311 ADC");
    add_kv(card, "3 seconds, then jack+speaker if plugged");
    char st[64];
    audio_mic_status(st, sizeof(st));
    add_kv(card, st);
    make_action(card, "Record", mic_clicked, NULL);
}

static void wifi_test_clicked(lv_event_t *e)
{
    (void)e;
    (void)net_wifi_test();
}

static void bt_test_clicked(lv_event_t *e)
{
    (void)e;
    (void)net_bt_test();
}

static void bt_device_clicked(lv_event_t *e)
{
    int index = (int)(intptr_t)lv_event_get_user_data(e);
    esp_err_t err = net_bt_pair(index);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "connect scanned BT device %d: %s", index, esp_err_to_name(err));
    }
}

static void fill_wifi_page(lv_obj_t *body)
{
    lv_obj_t *card = make_card(body, "Wi-Fi");
#if !BOARD_ENABLE_WIFI
    add_kv(card, "Disabled");
    return;
#else
    char line[160];
    char ip[16];
    snprintf(line, sizeof(line), "Board AP %s", BOARD_WIFI_AP_SSID);
    add_kv(card, line);
    net_wifi_get_ap_ip(ip, sizeof(ip));
    snprintf(line, sizeof(line), "AP addr  %s", ip);
    add_kv(card, line);
    snprintf(line, sizeof(line), "Upstream %s", BOARD_WIFI_SSID);
    add_kv(card, line);
    {
        char mac[18];
        net_wifi_get_mac(mac, sizeof(mac));
        snprintf(line, sizeof(line), "MAC      %s", mac);
    }
    s_wifi_mac = add_kv(card, line);
    net_wifi_status(line, sizeof(line));
    s_wifi_status = add_kv(card, line);
    net_wifi_get_ip(ip, sizeof(ip));
    snprintf(line, sizeof(line), "Address  %s", ip);
    s_wifi_ip = add_kv(card, line);
    add_kv(card, "Auto-connect, retry on drop");
    make_action(card, "Scan / Test", wifi_test_clicked, NULL);

    lv_obj_t *list = make_card(body, "Scanned APs");
    s_wifi_count = add_kv(list, "0 AP");
    net_wifi_ap_t aps[NET_WIFI_MAX];
    int n = net_wifi_copy(aps, NET_WIFI_MAX);
    for (int i = 0; i < NET_WIFI_MAX; i++) {
        if (i < n) {
            fmt_wifi_row(line, sizeof(line), i, &aps[i]);
        } else {
            snprintf(line, sizeof(line), " ");
        }
        s_wifi_rows[i] = add_kv(list, line);
        lv_obj_set_style_text_font(s_wifi_rows[i], &lv_font_montserrat_16, 0);
    }
    snprintf(line, sizeof(line), "%d AP%s", n, n == 1 ? "" : "s");
    set_label(s_wifi_count, line);
#endif
}

static void fill_bt_page(lv_obj_t *body)
{
    lv_obj_t *card = make_card(body, "Bluetooth");
#if !BOARD_ENABLE_BT
    add_kv(card, "Disabled");
    return;
#else
    char line[160];
    {
        char name[32];
        net_bt_get_name(name, sizeof(name));
        snprintf(line, sizeof(line), "Board    %s", name);
    }
    add_kv(card, line);
    snprintf(line, sizeof(line), "Target   %s", BOARD_BT_TARGET_NAME);
    add_kv(card, line);
    {
        char mac[18];
        net_bt_get_mac(mac, sizeof(mac));
        snprintf(line, sizeof(line), "MAC      %s", mac);
    }
    s_bt_mac = add_kv(card, line);
    net_bt_status(line, sizeof(line));
    s_bt_status = add_kv(card, line);
    s_bt_info = add_kv(card, net_bt_connected() ? "Connected" : "Advertising; connect with a BLE scanner app");
    make_action(card, "Scan / Test", bt_test_clicked, NULL);

    lv_obj_t *list = make_card(body, "Scanned devices");
    s_bt_count = add_kv(list, "0 device");
    net_bt_dev_t devs[NET_BT_MAX];
    int n = net_bt_copy(devs, NET_BT_MAX);
    for (int i = 0; i < NET_BT_MAX; i++) {
        if (i < n) {
            fmt_bt_row(line, sizeof(line), i, &devs[i]);
        } else {
            snprintf(line, sizeof(line), " ");
        }
        s_bt_rows[i] = add_kv(list, line);
        lv_obj_set_style_text_font(s_bt_rows[i], &lv_font_montserrat_16, 0);
        lv_obj_add_flag(s_bt_rows[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s_bt_rows[i], bt_device_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    snprintf(line, sizeof(line), "%d device%s", n, n == 1 ? "" : "s");
    set_label(s_bt_count, line);
#endif
}

static void fill_usb_page(lv_obj_t *body)
{
    lv_obj_t *card = make_card(body, "USB U-disk");
    add_kv(card, "One U-disk at a time");
    s_usb_status = add_kv(card, "Status   waiting");
    s_usb_info = add_kv(card, " ");
    s_usb_files = add_kv(card, " ");
    refresh_usb_live();
}

static void fill_settings_page(lv_obj_t *body)
{
    lv_obj_t *card = make_card(body, "Board");
    add_kv(card, BOARD_NAME);
    add_kv(card, BOARD_MCU);
    add_kv(card, BOARD_DISPLAY);
    add_kv(card, "TP GT911   SDA7 SCL8 RST23 INT6");
    add_kv(card, "ETH IP101GRI  MDC31 MDIO52 RST51 CLK50");
    add_kv(card, "USB HS host  one U-disk");
}

static void fill_files_page(lv_obj_t *body)
{
    lv_obj_t *card = make_card(body, "USB U-disk");
    s_files_usb = add_kv(card, " ");
    s_files_usb_list = add_kv(card, " ");

    sd_card_info_t sd;
    sd_card_get_info(&sd);
    card = make_card(body, "microSD");
    if (sd.mounted) {
        char line[160];
        snprintf(line, sizeof(line), "/sdcard  %s  %s  %u MB",
                 sd.name, sd.fs, (unsigned)sd.size_mb);
        s_sd_status = add_kv(card, line);
        snprintf(line, sizeof(line), "  %s", sd.listing);
        add_kv(card, line);
    } else {
        char line[80];
        snprintf(line, sizeof(line), "Not mounted  (%s)", sd.error[0] ? sd.error : "no card");
        s_sd_status = add_kv(card, line);
        add_kv(card, "SDIO 4-bit  D0-D3 GPIO39-42");
        add_kv(card, "CLK GPIO43  CMD GPIO44  LDO4 3.3V");
        add_kv(card, BOARD_ENABLE_SD ? "slot 0 IOMUX  (C6 uses slot 1)" : "test disabled");
        add_kv(card, "FAT32 and exFAT");
    }
    refresh_files_live();
}

static void fill_display_page(lv_obj_t *body)
{
    lv_obj_t *card = make_card(body, "Panel");
    add_kv(card, "ILI9881C  INX 7.0  800 x 1280");
    add_kv(card, "MIPI-DSI  2-lane  RGB565");
    add_kv(card, "BL GPIO27  RST GPIO45");
}

static void fill_system_page(lv_obj_t *body)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    char line[80];
    lv_obj_t *card = make_card(body, "Runtime");
    snprintf(line, sizeof(line), "CPU  %d cores  rev v%d.%d",
             chip.cores, chip.revision / 100, chip.revision % 100);
    add_kv(card, line);
    snprintf(line, sizeof(line), "Heap int   %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    add_kv(card, line);
    snprintf(line, sizeof(line), "Heap PSRAM %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    add_kv(card, line);
    snprintf(line, sizeof(line), "IDF  %s", CONFIG_IDF_TARGET);
    add_kv(card, line);

    lv_obj_t *flash = make_card(body, "Flash  DIO  16 MB  80 MHz");
    add_kv(flash, "0x2000    bootloader          24 KB");
    add_kv(flash, "0x8000    partition-table      4 KB");
    add_kv(flash, "0x9000    nvs                 24 KB");
    add_kv(flash, "0xF000    phy_init             4 KB");
    add_kv(flash, "0x10000   factory app          4 MB");
    add_kv(flash, "0x410000  storage FAT          1 MB");
}

static void open_app(app_id_t id)
{
    const app_info_t *app = NULL;
    for (size_t i = 0; i < sizeof(s_apps) / sizeof(s_apps[0]); i++) {
        if (s_apps[i].id == id) {
            app = &s_apps[i];
            break;
        }
    }
    if (app == NULL) {
        return;
    }
    lv_obj_t *body = open_page_shell(app);
    switch (id) {
    case APP_ETH:
        fill_eth_page(body);
        break;
    case APP_WIFI:
        fill_wifi_page(body);
        break;
    case APP_BT:
        fill_bt_page(body);
        break;
    case APP_SPK:
        fill_spk_page(body);
        break;
    case APP_MIC:
        fill_mic_page(body);
        break;
    case APP_HP:
        fill_hp_page(body);
        break;
    case APP_USB:
        fill_usb_page(body);
        break;
    case APP_SETTINGS:
        fill_settings_page(body);
        break;
    case APP_FILES:
        fill_files_page(body);
        break;
    case APP_DISPLAY:
        fill_display_page(body);
        break;
    case APP_SYSTEM:
        fill_system_page(body);
        break;
    default:
        break;
    }
}

static void format_date(char *dst, size_t len, const struct tm *tm)
{
    static const char *wday[] = {
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",
    };
    static const char *mon[] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December",
    };
    int wd = tm->tm_wday;
    int mo = tm->tm_mon;
    if (wd < 0 || wd > 6) {
        wd = 0;
    }
    if (mo < 0 || mo > 11) {
        mo = 0;
    }
    snprintf(dst, len, "%s, %s %d", wday[wd], mon[mo], tm->tm_mday);
}

static void time_sync_cb(struct timeval *tv)
{
    (void)tv;
    s_time_valid = true;
    s_sntp_wait_seconds = 0;
}

static void maybe_start_sntp(void)
{
    bool network_up = net_wifi_got_ip() || net_eth_got_ip();
    if (!network_up) {
        if (s_sntp_started) {
            esp_sntp_stop();
            s_sntp_started = false;
            s_sntp_wait_seconds = 0;
            ESP_LOGW(TAG, "SNTP stopped: no network address");
        }
        return;
    }
    if (!s_sntp_started) {
        s_sntp_started = true;
        s_sntp_wait_seconds = 0;
        setenv("TZ", "CST-8", 1);
        tzset();
        esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "ntp.aliyun.com");
        esp_sntp_setservername(1, "cn.pool.ntp.org");
        esp_sntp_setservername(2, "pool.ntp.org");
        esp_sntp_set_time_sync_notification_cb(time_sync_cb);
        esp_sntp_init();
        ESP_LOGI(TAG, "SNTP started immediately, 3 servers, CST-8");
        return;
    }
    if (!s_time_valid && ++s_sntp_wait_seconds >= 15) {
        s_sntp_wait_seconds = 0;
        if (esp_sntp_restart()) {
            ESP_LOGW(TAG, "SNTP not synchronized, retry now");
        } else {
            ESP_LOGW(TAG, "SNTP restart failed");
        }
    }
}

static void update_clock_labels(void)
{
    if (!s_time_valid) {
        time_t now = time(NULL);
        if (now > 1700000000) {
            s_time_valid = true;
        }
    }
    if (!s_time_valid) {
        /* No network time yet. Count up from 12:00. */
        const uint32_t h = (12 + (s_seconds / 3600)) % 24;
        const uint32_t m = (s_seconds / 60) % 60;
        lv_label_set_text_fmt(s_clock_label, "%02u:%02u", (unsigned)h, (unsigned)m);
        lv_label_set_text_fmt(s_status_time, "%02u:%02u", (unsigned)h, (unsigned)m);
        return;
    }
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    lv_label_set_text_fmt(s_clock_label, "%02d:%02d", tm.tm_hour, tm.tm_min);
    lv_label_set_text_fmt(s_status_time, "%02d:%02d", tm.tm_hour, tm.tm_min);
    char date[48];
    format_date(date, sizeof(date), &tm);
    lv_label_set_text(s_date_label, date);
    if (!s_logged_net) {
        s_logged_net = true;
        ESP_LOGI(TAG, "clock %04d-%02d-%02d %02d:%02d:%02d CST-8",
                 tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                 tm.tm_hour, tm.tm_min, tm.tm_sec);
    }
}

static void show_icon(lv_obj_t *icon, bool on)
{
    if (icon == NULL) {
        return;
    }
    if (on) {
        lv_obj_remove_flag(icon, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(icon, LV_OBJ_FLAG_HIDDEN);
    }
}

static void refresh_status_icons(void)
{
    bool wifi = net_wifi_got_ip();
    bool eth = net_eth_link_up() || net_eth_got_ip();
    bool bt = net_bt_connected();
    show_icon(s_icon_wifi, wifi);
    show_icon(s_icon_eth, eth);
    show_icon(s_icon_bt, bt);
    if (s_status) {
        lv_obj_update_layout(s_status);
        lv_obj_invalidate(s_status);
    }
    static int last = -1;
    int mask = (wifi ? 1 : 0) | (eth ? 2 : 0) | (bt ? 4 : 0);
    if (mask != last) {
        last = mask;
        ESP_LOGI(TAG, "status icons wifi=%d eth=%d bt=%d", wifi, eth, bt);
    }
}

static void refresh_eth_live(void)
{
    char line[80];
    char ip[16], mask[16], gw[16], dns[16], speed[16];
    net_eth_get_ip(ip, sizeof(ip));
    net_eth_get_mask(mask, sizeof(mask));
    net_eth_get_gw(gw, sizeof(gw));
    net_eth_get_dns(dns, sizeof(dns));
    net_eth_get_speed(speed, sizeof(speed));
    snprintf(line, sizeof(line), "Status   %s", net_eth_link_up() ? "UP" : "DOWN");
    set_label(s_eth_status, line);
    snprintf(line, sizeof(line), "Speed    %s", speed);
    set_label(s_eth_speed, line);
    snprintf(line, sizeof(line), "RX       %lu frames", (unsigned long)net_eth_rx_frames());
    set_label(s_eth_rx, line);
    snprintf(line, sizeof(line), "TX       %lu frames", (unsigned long)net_eth_tx_frames());
    set_label(s_eth_tx, line);
    snprintf(line, sizeof(line), "Address  %s", ip);
    set_label(s_eth_ip, line);
    snprintf(line, sizeof(line), "Mask     %s", mask);
    set_label(s_eth_mask, line);
    snprintf(line, sizeof(line), "Gateway  %s", gw);
    set_label(s_eth_gw, line);
    snprintf(line, sizeof(line), "DNS      %s", dns);
    set_label(s_eth_dns, line);
}

static void refresh_wifi_live(void)
{
    char line[160];
    char ip[16];
    net_wifi_status(line, sizeof(line));
    set_label(s_wifi_status, line);
    {
        char mac[18];
        net_wifi_get_mac(mac, sizeof(mac));
        snprintf(line, sizeof(line), "MAC      %s", mac);
        set_label(s_wifi_mac, line);
    }
    net_wifi_get_ip(ip, sizeof(ip));
    snprintf(line, sizeof(line), "Address  %s", ip);
    set_label(s_wifi_ip, line);

    net_wifi_ap_t aps[NET_WIFI_MAX];
    int n = net_wifi_copy(aps, NET_WIFI_MAX);
    snprintf(line, sizeof(line), "%d AP%s", n, n == 1 ? "" : "s");
    set_label(s_wifi_count, line);
    for (int i = 0; i < NET_WIFI_MAX; i++) {
        if (i < n) {
            fmt_wifi_row(line, sizeof(line), i, &aps[i]);
        } else {
            snprintf(line, sizeof(line), " ");
        }
        set_label(s_wifi_rows[i], line);
    }
}

static void refresh_bt_live(void)
{
    char line[160];
    net_bt_status(line, sizeof(line));
    set_label(s_bt_status, line);
    {
        char mac[18];
        net_bt_get_mac(mac, sizeof(mac));
        snprintf(line, sizeof(line), "MAC      %s", mac);
        set_label(s_bt_mac, line);
    }
    set_label(s_bt_info, net_bt_connected() ? "Connected" : "Advertising; connect with a BLE scanner app");

    net_bt_dev_t devs[NET_BT_MAX];
    int n = net_bt_copy(devs, NET_BT_MAX);
    snprintf(line, sizeof(line), "%d device%s", n, n == 1 ? "" : "s");
    set_label(s_bt_count, line);
    for (int i = 0; i < NET_BT_MAX; i++) {
        if (i < n) {
            fmt_bt_row(line, sizeof(line), i, &devs[i]);
        } else {
            snprintf(line, sizeof(line), " ");
        }
        set_label(s_bt_rows[i], line);
    }
}

static void refresh_usb_live(void)
{
    if (s_usb_status == NULL) {
        return;
    }
    usb_port_dev_t ports[USB_PORT_SLOTS];
    int n = 0;
    char status[64];
    char detail[160];
    usb_ports_snapshot(ports, &n);
    usb_ports_bus_text(status, sizeof(status), detail, sizeof(detail));
    set_label(s_usb_status, status);
    if (n == 0 || !ports[0].connected) {
        set_label(s_usb_info, detail);
        set_label(s_usb_files, " ");
        return;
    }
    char line[160];
    snprintf(line, sizeof(line), "%s  %u MB  VID %04X  PID %04X",
             ports[0].product, (unsigned)ports[0].size_mb, ports[0].vid, ports[0].pid);
    set_label(s_usb_info, line);
    snprintf(line, sizeof(line), "%s", ports[0].listing[0] ? ports[0].listing : " ");
    set_label(s_usb_files, line);
}

static void refresh_files_live(void)
{
    if (s_files_usb != NULL) {
        usb_port_dev_t ports[USB_PORT_SLOTS];
        int n = 0;
        char status[64];
        char detail[160];
        usb_ports_snapshot(ports, &n);
        usb_ports_bus_text(status, sizeof(status), detail, sizeof(detail));
        if (n > 0 && ports[0].connected) {
            char line[160];
            if (ports[0].mounted) {
                snprintf(line, sizeof(line), "%s  %s  %u MB",
                         ports[0].mount, ports[0].product, (unsigned)ports[0].size_mb);
            } else {
                snprintf(line, sizeof(line), "%s  %u MB  not mounted",
                         ports[0].product, (unsigned)ports[0].size_mb);
            }
            set_label(s_files_usb, line);
            set_label(s_files_usb_list, ports[0].listing[0] ? ports[0].listing : " ");
        } else {
            set_label(s_files_usb, status);
            set_label(s_files_usb_list, detail);
        }
    }
    if (s_sd_status == NULL) {
        return;
    }
    sd_card_info_t sd;
    sd_card_get_info(&sd);
    char line[160];
    if (sd.mounted) {
        snprintf(line, sizeof(line), "/sdcard  %s  %s  %u MB",
                 sd.name, sd.fs, (unsigned)sd.size_mb);
    } else {
        snprintf(line, sizeof(line), "Not mounted  (%s)", sd.error[0] ? sd.error : "no card");
    }
    set_label(s_sd_status, line);
}

static void clock_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    maybe_start_sntp();
    if (!s_time_valid) {
        s_seconds++;
    }
    /* Home stays underneath a sub-page. s_page is not cleared on return,
     * so keep the clock and the status icons updating whenever home is shown. */
    bool home = (s_page == NULL) || lv_obj_has_flag(s_page, LV_OBJ_FLAG_HIDDEN);
    if (home) {
        update_clock_labels();
        refresh_status_icons();
    } else if (s_page_id == APP_ETH) {
        refresh_eth_live();
    } else if (s_page_id == APP_WIFI) {
        refresh_wifi_live();
    } else if (s_page_id == APP_BT) {
        refresh_bt_live();
    } else if (s_page_id == APP_FILES) {
        refresh_files_live();
    } else if (s_page_id == APP_USB) {
        refresh_usb_live();
    }
}

static lv_obj_t *make_app_tile(lv_obj_t *parent, const app_info_t *app)
{
    lv_obj_t *tile = lv_obj_create(parent);
    lv_obj_remove_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(tile, 176, 148);
    lv_obj_set_style_bg_opa(tile, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(tile, 0, 0);
    lv_obj_set_style_pad_all(tile, 0, 0);
    lv_obj_set_flex_flow(tile, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(tile, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(tile, 14, 0);
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(tile, app_clicked, LV_EVENT_CLICKED, (void *)app);

    lv_obj_t *icon = lv_obj_create(tile);
    lv_obj_remove_flag(icon, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(icon, ICON_SZ, ICON_SZ);
    lv_obj_set_style_radius(icon, ICON_RADIUS, 0);
    lv_obj_set_style_bg_color(icon, lv_color_hex(app->color), 0);
    lv_obj_set_style_bg_opa(icon, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(icon, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(icon, 0, 0);
    lv_obj_set_style_pad_all(icon, 0, 0);
    lv_obj_add_flag(icon, LV_OBJ_FLAG_EVENT_BUBBLE);

    lv_obj_t *sym = lv_label_create(icon);
    lv_label_set_text(sym, app->symbol);
    lv_obj_set_style_text_color(sym, lv_color_white(), 0);
    lv_obj_set_style_text_font(sym, &lv_font_montserrat_28, 0);
    lv_obj_add_flag(sym, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_center(sym);

    lv_obj_t *name = lv_label_create(tile);
    lv_label_set_text(name, app->name);
    lv_obj_set_style_text_color(name, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_font(name, &lv_font_montserrat_16, 0);
    return tile;
}

static void create_nav_bar(void)
{
    s_nav = lv_obj_create(lv_layer_sys());
    lv_obj_set_size(s_nav, BOARD_LCD_H_RES, NAV_H);
    lv_obj_align(s_nav, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_radius(s_nav, 0, 0);
    lv_obj_set_style_bg_color(s_nav, lv_color_hex(COL_NAV_BG), 0);
    lv_obj_set_style_bg_opa(s_nav, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_nav, 0, 0);
    lv_obj_set_style_pad_hor(s_nav, 80, 0);
    lv_obj_set_flex_flow(s_nav, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_nav, LV_FLEX_ALIGN_SPACE_AROUND, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(s_nav, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *back = lv_obj_create(s_nav);
    lv_obj_set_size(back, 64, 64);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(back, 0, 0);
    lv_obj_set_style_pad_all(back, 0, 0);
    lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(back, back_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_lbl = lv_label_create(back);
    lv_label_set_text(back_lbl, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_28, 0);
    lv_obj_add_flag(back_lbl, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_center(back_lbl);

    lv_obj_t *home = lv_obj_create(s_nav);
    lv_obj_set_size(home, 64, 64);
    lv_obj_set_style_radius(home, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(home, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(home, 0, 0);
    lv_obj_set_style_pad_all(home, 0, 0);
    lv_obj_add_flag(home, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(home, home_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *home_dot = lv_obj_create(home);
    lv_obj_set_size(home_dot, 28, 28);
    lv_obj_set_style_radius(home_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(home_dot, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(home_dot, 3, 0);
    lv_obj_set_style_border_color(home_dot, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_pad_all(home_dot, 0, 0);
    lv_obj_remove_flag(home_dot, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_center(home_dot);

    lv_obj_t *recents = lv_obj_create(s_nav);
    lv_obj_set_size(recents, 64, 64);
    lv_obj_set_style_bg_opa(recents, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(recents, 0, 0);
    lv_obj_set_style_pad_all(recents, 0, 0);
    lv_obj_add_flag(recents, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(recents, home_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *box = lv_obj_create(recents);
    lv_obj_set_size(box, 26, 20);
    lv_obj_set_style_radius(box, 4, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(box, 3, 0);
    lv_obj_set_style_border_color(box, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_pad_all(box, 0, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_center(box);
}

static lv_obj_t *add_spacer(lv_obj_t *parent)
{
    lv_obj_t *sp = lv_obj_create(parent);
    lv_obj_remove_style_all(sp);
    lv_obj_set_width(sp, LV_PCT(100));
    lv_obj_set_height(sp, 0);
    lv_obj_set_flex_grow(sp, 1);
    lv_obj_set_style_bg_opa(sp, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(sp, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return sp;
}

static void add_wallpaper(lv_obj_t *scr)
{
    /* Full-screen paint so flex spacers cannot leave uncleared black bands. */
    lv_obj_t *wall = lv_obj_create(scr);
    lv_obj_remove_style_all(wall);
    lv_obj_set_size(wall, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_set_pos(wall, 0, 0);
    lv_obj_set_style_bg_opa(wall, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(wall, lv_color_hex(COL_WALLPAPER), 0);
    lv_obj_set_style_bg_grad_dir(wall, LV_GRAD_DIR_NONE, 0);
    lv_obj_add_flag(wall, LV_OBJ_FLAG_FLOATING);
    lv_obj_remove_flag(wall, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_move_background(wall);
}

void ui_home_create(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_WALLPAPER), 0);
    lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_NONE, 0);
    add_wallpaper(scr);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    s_home_root = lv_obj_create(scr);
    lv_obj_set_size(s_home_root, BOARD_LCD_H_RES, BOARD_LCD_V_RES - NAV_H);
    lv_obj_set_pos(s_home_root, 0, 0);
    lv_obj_set_style_radius(s_home_root, 0, 0);
    lv_obj_set_style_bg_opa(s_home_root, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_home_root, 0, 0);
    lv_obj_set_style_pad_all(s_home_root, 0, 0);
    lv_obj_set_flex_flow(s_home_root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_home_root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(s_home_root, LV_OBJ_FLAG_SCROLLABLE);

    s_status = lv_obj_create(s_home_root);
    lv_obj_t *status = s_status;
    lv_obj_set_size(status, LV_PCT(100), STATUS_H);
    lv_obj_set_style_radius(status, 0, 0);
    lv_obj_set_style_bg_color(status, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(status, LV_OPA_30, 0);
    lv_obj_set_style_border_width(status, 0, 0);
    lv_obj_set_style_pad_hor(status, 28, 0);
    lv_obj_set_flex_flow(status, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(status, LV_OBJ_FLAG_SCROLLABLE);

    s_status_time = lv_label_create(status);
    lv_obj_set_style_text_color(s_status_time, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_font(s_status_time, &lv_font_montserrat_18, 0);

    lv_obj_t *icons = lv_obj_create(status);
    lv_obj_remove_style_all(icons);
    lv_obj_set_height(icons, 28);
    lv_obj_set_width(icons, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(icons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(icons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(icons, 16, 0);
    lv_obj_add_flag(icons, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_remove_flag(icons, LV_OBJ_FLAG_SCROLLABLE);

    s_icon_wifi = lv_label_create(icons);
    lv_obj_set_style_text_color(s_icon_wifi, lv_color_white(), 0);
    lv_obj_set_style_text_font(s_icon_wifi, &lv_font_montserrat_20, 0);
    lv_label_set_text(s_icon_wifi, LV_SYMBOL_WIFI);
    lv_obj_add_flag(s_icon_wifi, LV_OBJ_FLAG_HIDDEN);

    s_icon_eth = lv_label_create(icons);
    lv_obj_set_style_text_color(s_icon_eth, lv_color_white(), 0);
    lv_obj_set_style_text_font(s_icon_eth, &lv_font_montserrat_20, 0);
    lv_label_set_text(s_icon_eth, LV_SYMBOL_UPLOAD);
    lv_obj_add_flag(s_icon_eth, LV_OBJ_FLAG_HIDDEN);

    s_icon_bt = lv_label_create(icons);
    lv_obj_set_style_text_color(s_icon_bt, lv_color_white(), 0);
    lv_obj_set_style_text_font(s_icon_bt, &lv_font_montserrat_20, 0);
    lv_label_set_text(s_icon_bt, LV_SYMBOL_BLUETOOTH);
    lv_obj_add_flag(s_icon_bt, LV_OBJ_FLAG_HIDDEN);

    add_spacer(s_home_root);

    lv_obj_t *clock_box = lv_obj_create(s_home_root);
    lv_obj_set_width(clock_box, LV_PCT(100));
    lv_obj_set_height(clock_box, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(clock_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(clock_box, 0, 0);
    lv_obj_set_style_pad_all(clock_box, 0, 0);
    lv_obj_set_flex_flow(clock_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(clock_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(clock_box, 8, 0);
    lv_obj_remove_flag(clock_box, LV_OBJ_FLAG_SCROLLABLE);

    s_clock_label = lv_label_create(clock_box);
    lv_obj_set_style_text_color(s_clock_label, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_font(s_clock_label, &lv_font_montserrat_48, 0);

    s_date_label = lv_label_create(clock_box);
    lv_label_set_text(s_date_label, "Thursday, October 8");
    lv_obj_set_style_text_color(s_date_label, lv_color_hex(COL_TEXT_DIM), 0);
    lv_obj_set_style_text_font(s_date_label, &lv_font_montserrat_18, 0);

    lv_obj_t *grid = lv_obj_create(s_home_root);
    lv_obj_set_width(grid, 760);
    lv_obj_set_height(grid, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(grid, 0, 0);
    lv_obj_set_style_pad_all(grid, 0, 0);
    lv_obj_set_style_pad_row(grid, 8, 0);
    lv_obj_set_style_margin_top(grid, 36, 0);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    for (size_t i = 0; i < sizeof(s_apps) / sizeof(s_apps[0]); i++) {
        make_app_tile(grid, &s_apps[i]);
    }

    add_spacer(s_home_root);

    lv_obj_t *site = lv_label_create(s_home_root);
    lv_label_set_text(site, "www.microtech-lcd.com");
    lv_obj_set_style_text_color(site, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_opa(site, LV_OPA_80, 0);
    lv_obj_set_style_text_font(site, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_letter_space(site, 2, 0);
    lv_obj_set_style_margin_bottom(site, 18, 0);

    create_nav_bar();
    s_seconds = 0;
    update_clock_labels();
    refresh_status_icons();
    ESP_LOGI(TAG, "clock default 12:00 until Wi-Fi or Ethernet time");
    lv_timer_create(clock_timer_cb, 1000, NULL);
    lv_obj_invalidate(scr);
}
