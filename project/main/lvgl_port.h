#pragma once

#include "esp_err.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t lvgl_port_init(esp_lcd_panel_handle_t panel);
esp_err_t lvgl_port_start(void);
esp_err_t lvgl_port_add_touch(esp_lcd_touch_handle_t tp);
void lvgl_port_refresh(void);
bool lvgl_port_lock(int timeout_ms);
void lvgl_port_unlock(void);
lv_display_t *lvgl_port_get_display(void);

#ifdef __cplusplus
}
#endif
