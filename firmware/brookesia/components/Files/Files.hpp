#pragma once

#include "systems/phone/esp_brookesia_phone_app.hpp"
#include "lvgl.h"
#include <string>
#include <vector>

namespace esp_brookesia::apps {

/** Android-style file browser for the SD card and a USB disk. */
class Files : public systems::phone::App {
public:
    static Files *requestInstance(bool use_status_bar = true, bool use_navigation_bar = false);
    ~Files();

    bool run() override;
    bool back() override;
    bool close() override;

protected:
    Files(bool use_status_bar, bool use_navigation_bar);

private:
    struct Entry {
        std::string name;
        bool dir;
        uint64_t size;
    };

    static Files *_instance;
    lv_obj_t *root = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *list = nullptr;
    lv_timer_t *timer = nullptr;
    std::string cwd;          // empty = storage picker
    std::string root_path;    // /sdcard or /usb0
    bool usb_seen = false;
    bool usb_present = false;
    bool sd_seen = false;

    void build();
    void showPicker();
    void showDir(const std::string &path);
    void openEntry(const Entry &entry);
    static void timer_cb(lv_timer_t *timer);
    static void back_cb(lv_event_t *e);
    static void row_cb(lv_event_t *e);
};

} // namespace esp_brookesia::apps
