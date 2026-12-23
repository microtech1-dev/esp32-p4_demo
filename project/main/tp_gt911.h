#pragma once

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "esp_lcd_touch.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t tp_gt911_init(void);
esp_lcd_touch_handle_t tp_gt911_get_handle(void);
i2c_master_bus_handle_t tp_gt911_get_bus(void);

#ifdef __cplusplus
}
#endif
