/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * MIPI-DSI bring-up for INX 7.0 F070A62-601 (ILI9881C, 2-lane, 800x1280).
 * Pins from MT-ESP32-P4RASPBERRY-V09:
 *   GPIO27 MIPI_LCD_EN  (backlight enable, active high)
 *   GPIO45 MIPI_RESET   (panel reset, active low)
 * Touch is not initialized.
 */

#include "lcd_mipi.h"

#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_lcd_ili9881c.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ili9881c_f070a62.h"

static const char *TAG = "lcd_mipi";

static esp_lcd_panel_handle_t s_panel;

static esp_err_t lcd_reset_pin(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BOARD_LCD_RST_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "LCD RST GPIO config failed");
    ESP_RETURN_ON_ERROR(gpio_set_level(BOARD_LCD_RST_GPIO, 1), TAG, "LCD RST high failed");
    vTaskDelay(pdMS_TO_TICKS(20));
    ESP_RETURN_ON_ERROR(gpio_set_level(BOARD_LCD_RST_GPIO, 0), TAG, "LCD RST low failed");
    vTaskDelay(pdMS_TO_TICKS(20));
    ESP_RETURN_ON_ERROR(gpio_set_level(BOARD_LCD_RST_GPIO, 1), TAG, "LCD RST high failed");
    vTaskDelay(pdMS_TO_TICKS(120));
    ESP_LOGI(TAG, "MIPI_RESET GPIO%d  H-L-H done", BOARD_LCD_RST_GPIO);
    return ESP_OK;
}

esp_err_t lcd_mipi_backlight_on(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BOARD_LCD_BL_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "LCD_EN GPIO config failed");
    ESP_RETURN_ON_ERROR(gpio_set_level(BOARD_LCD_BL_GPIO, 1), TAG, "LCD_EN high failed");
    ESP_LOGI(TAG, "MIPI_LCD_EN GPIO%d = 1 (backlight on)", BOARD_LCD_BL_GPIO);
    return ESP_OK;
}

static esp_err_t lcd_dsi_phy_power_on(void)
{
    static esp_ldo_channel_handle_t phy_pwr_chan;
    esp_ldo_channel_config_t ldo_cfg = {
        .chan_id = BOARD_MIPI_DPHY_LDO_CHAN,
        .voltage_mv = BOARD_MIPI_DPHY_LDO_MV,
    };
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo_cfg, &phy_pwr_chan), TAG,
                        "Acquire LDO for MIPI DPHY failed");
    ESP_LOGI(TAG, "MIPI DPHY LDO_VO%d = %d mV", BOARD_MIPI_DPHY_LDO_CHAN, BOARD_MIPI_DPHY_LDO_MV);
    return ESP_OK;
}

esp_err_t lcd_mipi_init(void)
{
    ESP_RETURN_ON_ERROR(lcd_dsi_phy_power_on(), TAG, "DPHY power failed");
    ESP_RETURN_ON_ERROR(lcd_reset_pin(), TAG, "panel reset failed");

    esp_lcd_dsi_bus_handle_t dsi_bus = NULL;
    esp_lcd_dsi_bus_config_t bus_config = {
        .bus_id = 0,
        .num_data_lanes = BOARD_LCD_MIPI_LANES,
        .phy_clk_src = 0,
        .lane_bit_rate_mbps = BOARD_LCD_LANE_BITRATE_MBPS,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_config, &dsi_bus), TAG, "New DSI bus failed");

    esp_lcd_panel_io_handle_t io = NULL;
    esp_lcd_dbi_io_config_t dbi_config = ILI9881C_PANEL_IO_DBI_CONFIG();
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(dsi_bus, &dbi_config, &io), TAG, "New DBI IO failed");

    esp_lcd_dpi_panel_config_t dpi_config =
        ILI9881C_F070A62_800_1280_60HZ_DPI_CONFIG(LCD_COLOR_PIXEL_FORMAT_RGB565);

    ili9881c_vendor_config_t vendor_config = {
        .init_cmds = ili9881c_f070a62_init_cmds,
        .init_cmds_size = ILI9881C_F070A62_INIT_CMDS_SIZE,
        .mipi_config = {
            .dsi_bus = dsi_bus,
            .dpi_config = &dpi_config,
            .lane_num = BOARD_LCD_MIPI_LANES,
        },
    };

    esp_lcd_panel_dev_config_t panel_dev_config = {
        .reset_gpio_num = GPIO_NUM_NC,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = &vendor_config,
    };

    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ili9881c(io, &panel_dev_config, &s_panel), TAG,
                        "New ILI9881C panel failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "ILI9881C init failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "display on failed");

    ESP_LOGI(TAG, "ILI9881C 800x1280 2-lane ready (backlight after first UI frame)");
    return ESP_OK;
}

esp_lcd_panel_handle_t lcd_mipi_get_panel(void)
{
    return s_panel;
}
