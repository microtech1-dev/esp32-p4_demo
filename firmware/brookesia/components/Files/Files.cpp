#include "Files.hpp"
#include "UsbMsc.hpp"

#include <algorithm>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "bsp/esp-bsp.h"
#include "esp_log.h"

#define ESP_UTILS_LOG_TAG "BS:Files"
#include "esp_lib_utils.h"

LV_IMG_DECLARE(img_app_files);

namespace esp_brookesia::apps {

static constexpr int MARGIN = 24;
static constexpr int ROW_H = 84;

Files *Files::_instance = nullptr;

Files *Files::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (!_instance) {
        _instance = new Files(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

Files::Files(bool use_status_bar, bool use_navigation_bar)
    : App("Files", &img_app_files, true, use_status_bar, use_navigation_bar)
{
}

Files::~Files() = default;

static std::string human_size(uint64_t n)
{
    char buf[24];
    if (n < 1024) {
        snprintf(buf, sizeof(buf), "%u B", (unsigned)n);
    } else if (n < 1024 * 1024) {
        snprintf(buf, sizeof(buf), "%.1f KB", n / 1024.0);
    } else {
        snprintf(buf, sizeof(buf), "%.1f MB", n / (1024.0 * 1024.0));
    }
    return buf;
}

bool Files::run()
{
    usb_msc_start();
    if (!bsp_sdcard) {
        bsp_sdcard_mount();
    }
    cwd.clear();
    root_path.clear();
    build();
    showPicker();
    timer = lv_timer_create(timer_cb, 500, this);
    return true;
}

bool Files::back()
{
    if (!cwd.empty()) {
        if (cwd == root_path) {
            cwd.clear();
            root_path.clear();
            showPicker();
        } else {
            auto slash = cwd.find_last_of('/');
            cwd = (slash == std::string::npos || slash == 0) ? root_path : cwd.substr(0, slash);
            if (cwd.size() < root_path.size()) {
                cwd = root_path;
            }
            showDir(cwd);
        }
        return true;
    }
    return notifyCoreClosed();
}

bool Files::close()
{
    if (timer) {
        lv_timer_delete(timer);
        timer = nullptr;
    }
    if (root) {
        lv_obj_del(root);
        root = nullptr;
        title = nullptr;
        list = nullptr;
    }
    return true;
}

void Files::build()
{
    lv_obj_clean(lv_scr_act());
    root = lv_obj_create(lv_scr_act());
    lv_obj_set_size(root, BSP_LCD_H_RES, BSP_LCD_V_RES);
    lv_obj_set_style_bg_color(root, lv_color_black(), 0);
    lv_obj_set_style_border_width(root, 0, 0);
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_style_radius(root, 0, 0);

    lv_obj_t *back = lv_button_create(root);
    lv_obj_set_size(back, 120, 64);
    lv_obj_align(back, LV_ALIGN_TOP_LEFT, MARGIN, 70);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x38393A), 0);
    lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, this);
    lv_obj_t *back_lbl = lv_label_create(back);
    lv_label_set_text(back_lbl, LV_SYMBOL_LEFT " Back");
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_22, 0);
    lv_obj_center(back_lbl);

    title = lv_label_create(root);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_30, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 84);

    list = lv_list_create(root);
    lv_obj_set_size(list, BSP_LCD_H_RES - MARGIN * 2, BSP_LCD_V_RES - 180);
    lv_obj_align(list, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_set_style_bg_color(list, lv_color_black(), 0);
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_pad_row(list, 4, 0);
}

static lv_obj_t *add_row(lv_obj_t *list, const char *icon, const char *text, const char *detail, void *user)
{
    lv_obj_t *btn = lv_list_add_btn(list, icon, text);
    lv_obj_set_height(btn, ROW_H);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x38393A), 0);
    lv_obj_set_style_text_font(btn, &lv_font_montserrat_26, 0);
    lv_obj_set_style_text_color(btn, lv_color_white(), 0);
    lv_obj_set_style_radius(btn, 10, 0);
    if (detail && detail[0]) {
        lv_obj_t *lbl = lv_label_create(btn);
        lv_label_set_text(lbl, detail);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xAAAAAA), 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_20, 0);
        lv_obj_align(lbl, LV_ALIGN_RIGHT_MID, -8, 0);
    }
    lv_obj_set_user_data(btn, user);
    return btn;
}

void Files::showPicker()
{
    lv_label_set_text(title, "Files");
    lv_obj_clean(list);
    sd_seen = bsp_sdcard != nullptr;
    usb_seen = usb_msc_mounted();
    char present[48] = {};
    usb_msc_status(present, sizeof(present));
    usb_present = present[0] != '\0';

    lv_obj_t *sd = add_row(list, LV_SYMBOL_SD_CARD, "SD card",
                           sd_seen ? "/sdcard" : "Not inserted", (void *)(intptr_t)1);
    lv_obj_add_event_cb(sd, row_cb, LV_EVENT_CLICKED, this);
    if (!sd_seen) {
        lv_obj_add_state(sd, LV_STATE_DISABLED);
    }

    char usb_detail[48] = {};
    usb_msc_status(usb_detail, sizeof(usb_detail));
    lv_obj_t *usb = add_row(list, LV_SYMBOL_USB, "USB drive",
                            usb_detail[0] ? usb_detail : "Not inserted",
                            (void *)(intptr_t)2);
    lv_obj_add_event_cb(usb, row_cb, LV_EVENT_CLICKED, this);
    if (!usb_seen) {
        lv_obj_add_state(usb, LV_STATE_DISABLED);
    }
}

void Files::showDir(const std::string &path)
{
    cwd = path;
    const char *name = path.c_str();
    if (path == "/sdcard") {
        name = "SD card";
    } else if (path == "/usb0") {
        name = "USB drive";
    } else {
        auto slash = path.find_last_of('/');
        if (slash != std::string::npos) {
            name = path.c_str() + slash + 1;
        }
    }
    lv_label_set_text(title, name);
    lv_obj_clean(list);

    DIR *dir = opendir(path.c_str());
    if (!dir) {
        add_row(list, LV_SYMBOL_WARNING, "Cannot open folder", "", nullptr);
        return;
    }
    std::vector<Entry> entries;
    while (dirent *ent = readdir(dir)) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        Entry e;
        e.name = ent->d_name;
        std::string full = path + "/" + e.name;
        struct stat st = {};
        e.dir = false;
        e.size = 0;
        if (stat(full.c_str(), &st) == 0) {
            e.dir = S_ISDIR(st.st_mode);
            e.size = (uint64_t)st.st_size;
        } else if (ent->d_type == DT_DIR) {
            e.dir = true;
        }
        entries.push_back(std::move(e));
        if (entries.size() >= 200) {
            break;
        }
    }
    closedir(dir);
    std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
        if (a.dir != b.dir) {
            return a.dir;
        }
        return a.name < b.name;
    });
    if (entries.empty()) {
        add_row(list, LV_SYMBOL_DIRECTORY, "Empty folder", "", nullptr);
        return;
    }
    for (const Entry &e : entries) {
        std::string detail = e.dir ? "" : human_size(e.size);
        // Row user data is the index encoded in the pointer; names live in the button text.
        lv_obj_t *btn = add_row(list, e.dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE,
                                e.name.c_str(), detail.c_str(), nullptr);
        lv_obj_add_event_cb(btn, row_cb, LV_EVENT_CLICKED, this);
    }
}

void Files::openEntry(const Entry &entry)
{
    if (!entry.dir) {
        return;
    }
    showDir(cwd + "/" + entry.name);
}

void Files::timer_cb(lv_timer_t *t)
{
    Files *self = static_cast<Files *>(lv_timer_get_user_data(t));
    if (!self->cwd.empty()) {
        bool still = (self->root_path == "/sdcard" && bsp_sdcard) ||
                     (self->root_path == "/usb0" && usb_msc_mounted());
        if (!still) {
            self->cwd.clear();
            self->root_path.clear();
            self->showPicker();
        }
        return;
    }
    bool sd = bsp_sdcard != nullptr;
    bool usb = usb_msc_mounted();
    char usb_detail[48] = {};
    usb_msc_status(usb_detail, sizeof(usb_detail));
    bool usb_present = usb_detail[0] != '\0';
    if (sd != self->sd_seen || usb != self->usb_seen || usb_present != self->usb_present) {
        self->showPicker();
    }
}

void Files::back_cb(lv_event_t *e)
{
    Files *self = static_cast<Files *>(lv_event_get_user_data(e));
    self->back();
}

void Files::row_cb(lv_event_t *e)
{
    Files *self = static_cast<Files *>(lv_event_get_user_data(e));
    lv_obj_t *btn = static_cast<lv_obj_t *>(lv_event_get_current_target(e));
    if (self->cwd.empty()) {
        intptr_t which = (intptr_t)lv_obj_get_user_data(btn);
        if (which == 1 && bsp_sdcard) {
            self->root_path = "/sdcard";
            self->showDir(self->root_path);
        } else if (which == 2 && usb_msc_mounted()) {
            self->root_path = "/usb0";
            self->showDir(self->root_path);
        }
        return;
    }
    const char *name = lv_list_get_button_text(self->list, btn);
    if (!name) {
        return;
    }
    std::string full = self->cwd + "/" + name;
    struct stat st = {};
    if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
        self->showDir(full);
    }
}

} // namespace esp_brookesia::apps
