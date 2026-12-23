/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * GT911 on I2C0, schematic V09:
 *   SDA=GPIO7  SCL=GPIO8  RST=GPIO23  INT=GPIO21
 */

#include "tp_gt911.h"

#include "board_pins.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_log.h"
#include "ili9881c_f070a62.h"

static const char *TAG = "tp_gt911";

#define I2C_PROBE_TIMEOUT_MS    50

static i2c_master_bus_handle_t s_i2c_bus;
static esp_lcd_touch_handle_t s_touch;

static const char *i2c_device_name(uint8_t addr)
{
    switch (addr) {
    case BOARD_I2C_ADDR_ES8311:
        return "ES8311 audio codec";
    case BOARD_I2C_ADDR_GT911:
        return "GT911 touch (0x5D)";
    case BOARD_I2C_ADDR_GT911_B:
        return "GT911 touch (0x14)";
    default:
        return "unknown";
    }
}

static void i2c_scan_bus(void)
{
    int found = 0;

    printf("I2C scan (7-bit addresses):\n");
    printf("     0  1  2  3  4  5  6  7  8  9  a  b  c  d  e  f\n");

    for (uint8_t addr = 0; addr < 0x78; ++addr) {
        if ((addr % 16) == 0) {
            printf("%02x: ", addr);
        }
        if (addr < 0x08) {
            printf("   ");
        } else if (i2c_master_probe(s_i2c_bus, addr, I2C_PROBE_TIMEOUT_MS) == ESP_OK) {
            printf("%02x ", addr);
            found++;
        } else {
            printf("-- ");
        }
        if ((addr % 16) == 15) {
            printf("\n");
        }
    }

    if (found == 0) {
        ESP_LOGW(TAG, "no I2C devices found");
        return;
    }

    ESP_LOGI(TAG, "found %d I2C device(s):", found);
    for (uint8_t addr = 0x08; addr < 0x78; ++addr) {
        if (i2c_master_probe(s_i2c_bus, addr, I2C_PROBE_TIMEOUT_MS) == ESP_OK) {
            ESP_LOGI(TAG, "  0x%02X  %s", addr, i2c_device_name(addr));
        }
    }
}

static esp_err_t create_gt911(uint8_t addr)
{
    esp_lcd_panel_io_handle_t tp_io = NULL;
    esp_lcd_panel_io_i2c_config_t io_config = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
    io_config.dev_addr = addr;
    io_config.scl_speed_hz = BOARD_I2C_FREQ_HZ;
    io_config.transaction_timeout_ms = 100;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(s_i2c_bus, &io_config, &tp_io), TAG, "GT911 panel IO failed");

    esp_lcd_touch_io_gt911_config_t gt911_addr_cfg = {
        .dev_addr = addr,
    };
    const esp_lcd_touch_config_t tp_cfg = {
        .x_max = BOARD_LCD_H_RES,
        .y_max = BOARD_LCD_V_RES,
        .rst_gpio_num = BOARD_TP_RST_GPIO,
        .int_gpio_num = BOARD_TP_INT_GPIO,
        .levels = {
            .reset = 0,
            .interrupt = 0,
        },
        .flags = {
            .swap_xy = 0,
            .mirror_x = 0,
            .mirror_y = 0,
        },
        .driver_data = &gt911_addr_cfg,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_touch_new_i2c_gt911(tp_io, &tp_cfg, &s_touch), TAG, "GT911 create failed");
    ESP_LOGI(TAG, "GT911 ready  addr=0x%02X  RST=GPIO%d  INT=GPIO%d  %dx%d",
             addr, BOARD_TP_RST_GPIO, BOARD_TP_INT_GPIO, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    return ESP_OK;
}

esp_err_t tp_gt911_init(void)
{
    const i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = BOARD_I2C_PORT,
        .scl_io_num = BOARD_I2C_SCL_GPIO,
        .sda_io_num = BOARD_I2C_SDA_GPIO,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = false,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &s_i2c_bus), TAG, "I2C0 bus failed");
    ESP_LOGI(TAG, "I2C0 ready  SDA=GPIO%d SCL=GPIO%d  %d Hz",
             BOARD_I2C_SDA_GPIO, BOARD_I2C_SCL_GPIO, BOARD_I2C_FREQ_HZ);

    i2c_scan_bus();

    /* RST+INT during init select the I2C address: INT=0 -> 0x5D, INT=1 -> 0x14. */
    esp_err_t err = create_gt911(ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "GT911 0x%02X failed (%s), trying 0x%02X",
                 ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS, esp_err_to_name(err),
                 ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP);
        err = create_gt911(ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP);
    }
    if (err == ESP_OK) {
        i2c_scan_bus();
    }
    return err;
}

esp_lcd_touch_handle_t tp_gt911_get_handle(void)
{
    return s_touch;
}

i2c_master_bus_handle_t tp_gt911_get_bus(void)
{
    return s_i2c_bus;
}
