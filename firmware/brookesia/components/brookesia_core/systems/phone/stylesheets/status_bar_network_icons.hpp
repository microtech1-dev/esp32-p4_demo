#pragma once

#include "systems/phone/assets/esp_brookesia_phone_assets.h"
#include "systems/phone/widgets/status_bar/esp_brookesia_status_bar_icon.hpp"

namespace esp_brookesia::systems::phone {

constexpr StatusBarIcon::Data DARK_STATUS_BAR_WIFI = {
    .icon = {
        .image_num = 4,
        .images = {
            gui::StyleImage::IMAGE_RECOLOR_WHITE(&esp_brookesia_image_large_status_bar_wifi_close_36_36),
            gui::StyleImage::IMAGE_RECOLOR_WHITE(&esp_brookesia_image_large_status_bar_wifi_level1_36_36),
            gui::StyleImage::IMAGE_RECOLOR_WHITE(&esp_brookesia_image_large_status_bar_wifi_level2_36_36),
            gui::StyleImage::IMAGE_RECOLOR_WHITE(&esp_brookesia_image_large_status_bar_wifi_level3_36_36),
        },
    },
};

constexpr StatusBarIcon::Data DARK_STATUS_BAR_ETHERNET = {
    .icon = {
        .image_num = 2,
        .images = {
            gui::StyleImage::IMAGE_RECOLOR_WHITE(&esp_brookesia_image_large_status_bar_eth_disconnected_36_36),
            gui::StyleImage::IMAGE_RECOLOR_WHITE(&esp_brookesia_image_large_status_bar_eth_connected_36_36),
        },
    },
};

// Keep this order in sync with StatusBar::BluetoothState.
constexpr StatusBarIcon::Data DARK_STATUS_BAR_BLUETOOTH = {
    .icon = {
        .image_num = 4,
        .images = {
            gui::StyleImage::IMAGE_RECOLOR(&esp_brookesia_image_large_status_bar_bt_off_36_36, 0xD5DCE6),
            gui::StyleImage::IMAGE_RECOLOR_WHITE(&esp_brookesia_image_large_status_bar_bt_on_36_36),
            gui::StyleImage::IMAGE_RECOLOR(&esp_brookesia_image_large_status_bar_bt_on_36_36, 0xFFBF54),
            gui::StyleImage::IMAGE_RECOLOR(&esp_brookesia_image_large_status_bar_bt_connected_36_36, 0x55C5FF),
        },
    },
};

} // namespace esp_brookesia::systems::phone
