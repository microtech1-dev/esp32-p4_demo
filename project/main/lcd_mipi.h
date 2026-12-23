#pragma once

#include "esp_err.h"
#include "esp_lcd_panel_ops.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t lcd_mipi_init(void);
esp_err_t lcd_mipi_backlight_on(void);
esp_lcd_panel_handle_t lcd_mipi_get_panel(void);

#ifdef __cplusplus
}
#endif
