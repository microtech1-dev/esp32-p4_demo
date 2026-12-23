#pragma once

#include "esp_lcd_ili9881c.h"

#ifdef __cplusplus
extern "C" {
#endif

/* INX 7.0 F070A62-601, ILI9881C, 2-lane MIPI-DSI, 800x1280.
 * Converted from vendor file:
 *   ILI9881C_INX7.0_F070A62-601 gamma2.2 2-lane
 * Live gamma table in that file is the uncommented 2.0 set.
 *
 * Vendor DPI timing:
 *   HSA=20 HBP=20 HFP=40  VSA=4 VBP=12 VFP=20  PLL_CLOCK=410
 * 60 Hz pixel clock ~= 800+80 x 1280+36 x 60 = 69.5 MHz.
 */

#define BOARD_LCD_H_RES                 800
#define BOARD_LCD_V_RES                 1280
#define BOARD_LCD_MIPI_LANES            2
#define BOARD_LCD_DPI_CLK_MHZ           70
#define BOARD_LCD_LANE_BITRATE_MBPS     820
#define BOARD_MIPI_DPHY_LDO_CHAN        3
#define BOARD_MIPI_DPHY_LDO_MV          2500

#define ILI9881C_F070A62_800_1280_60HZ_DPI_CONFIG(px_format) \
    {                                                        \
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,         \
        .dpi_clock_freq_mhz = BOARD_LCD_DPI_CLK_MHZ,         \
        .virtual_channel = 0,                                \
        WAVESHARE_LCD_DPI_CONFIG_COLOR_FORMAT(px_format),    \
        .num_fbs = 1,                                        \
        .video_timing = {                                    \
            .h_size = BOARD_LCD_H_RES,                       \
            .v_size = BOARD_LCD_V_RES,                       \
            .hsync_pulse_width = 20,                         \
            .hsync_back_porch = 20,                          \
            .hsync_front_porch = 40,                         \
            .vsync_pulse_width = 4,                          \
            .vsync_back_porch = 12,                          \
            .vsync_front_porch = 20,                         \
        },                                                   \
        WAVESHARE_LCD_DPI_CONFIG_DMA2D                       \
    }

static const ili9881c_lcd_init_cmd_t ili9881c_f070a62_init_cmds[] = {
    {0xFF, (uint8_t[]){0x98, 0x81, 0x03}, 3, 0},
    {0x01, (uint8_t[]){0x00}, 1, 0},
    {0x02, (uint8_t[]){0x00}, 1, 0},
    {0x03, (uint8_t[]){0x53}, 1, 0},
    {0x04, (uint8_t[]){0x53}, 1, 0},
    {0x05, (uint8_t[]){0x13}, 1, 0},
    {0x06, (uint8_t[]){0x04}, 1, 0},
    {0x07, (uint8_t[]){0x02}, 1, 0},
    {0x08, (uint8_t[]){0x02}, 1, 0},
    {0x09, (uint8_t[]){0x00}, 1, 0},
    {0x0A, (uint8_t[]){0x00}, 1, 0},
    {0x0B, (uint8_t[]){0x00}, 1, 0},
    {0x0C, (uint8_t[]){0x00}, 1, 0},
    {0x0D, (uint8_t[]){0x00}, 1, 0},
    {0x0E, (uint8_t[]){0x00}, 1, 0},
    {0x0F, (uint8_t[]){0x00}, 1, 0},
    {0x10, (uint8_t[]){0x00}, 1, 0},
    {0x11, (uint8_t[]){0x00}, 1, 0},
    {0x12, (uint8_t[]){0x00}, 1, 0},
    {0x13, (uint8_t[]){0x00}, 1, 0},
    {0x14, (uint8_t[]){0x00}, 1, 0},
    {0x15, (uint8_t[]){0x00}, 1, 0},
    {0x16, (uint8_t[]){0x00}, 1, 0},
    {0x17, (uint8_t[]){0x00}, 1, 0},
    {0x18, (uint8_t[]){0x00}, 1, 0},
    {0x19, (uint8_t[]){0x00}, 1, 0},
    {0x1A, (uint8_t[]){0x00}, 1, 0},
    {0x1B, (uint8_t[]){0x00}, 1, 0},
    {0x1C, (uint8_t[]){0x00}, 1, 0},
    {0x1D, (uint8_t[]){0x00}, 1, 0},
    {0x1E, (uint8_t[]){0xC0}, 1, 0},
    {0x1F, (uint8_t[]){0x80}, 1, 0},
    {0x20, (uint8_t[]){0x02}, 1, 0},
    {0x21, (uint8_t[]){0x09}, 1, 0},
    {0x22, (uint8_t[]){0x00}, 1, 0},
    {0x23, (uint8_t[]){0x00}, 1, 0},
    {0x24, (uint8_t[]){0x00}, 1, 0},
    {0x25, (uint8_t[]){0x00}, 1, 0},
    {0x26, (uint8_t[]){0x00}, 1, 0},
    {0x27, (uint8_t[]){0x00}, 1, 0},
    {0x28, (uint8_t[]){0x55}, 1, 0},
    {0x29, (uint8_t[]){0x03}, 1, 0},
    {0x2A, (uint8_t[]){0x00}, 1, 0},
    {0x2B, (uint8_t[]){0x00}, 1, 0},
    {0x2C, (uint8_t[]){0x00}, 1, 0},
    {0x2D, (uint8_t[]){0x00}, 1, 0},
    {0x2E, (uint8_t[]){0x00}, 1, 0},
    {0x2F, (uint8_t[]){0x00}, 1, 0},
    {0x30, (uint8_t[]){0x00}, 1, 0},
    {0x31, (uint8_t[]){0x00}, 1, 0},
    {0x32, (uint8_t[]){0x00}, 1, 0},
    {0x33, (uint8_t[]){0x00}, 1, 0},
    {0x34, (uint8_t[]){0x00}, 1, 0},
    {0x35, (uint8_t[]){0x00}, 1, 0},
    {0x36, (uint8_t[]){0x00}, 1, 0},
    {0x37, (uint8_t[]){0x00}, 1, 0},
    {0x38, (uint8_t[]){0x3C}, 1, 0},
    {0x39, (uint8_t[]){0x00}, 1, 0},
    {0x3A, (uint8_t[]){0x00}, 1, 0},
    {0x3B, (uint8_t[]){0x00}, 1, 0},
    {0x3C, (uint8_t[]){0x00}, 1, 0},
    {0x3D, (uint8_t[]){0x00}, 1, 0},
    {0x3E, (uint8_t[]){0x00}, 1, 0},
    {0x3F, (uint8_t[]){0x00}, 1, 0},
    {0x40, (uint8_t[]){0x00}, 1, 0},
    {0x41, (uint8_t[]){0x00}, 1, 0},
    {0x42, (uint8_t[]){0x00}, 1, 0},
    {0x43, (uint8_t[]){0x00}, 1, 0},
    {0x44, (uint8_t[]){0x00}, 1, 0},
    {0x50, (uint8_t[]){0x01}, 1, 0},
    {0x51, (uint8_t[]){0x23}, 1, 0},
    {0x52, (uint8_t[]){0x45}, 1, 0},
    {0x53, (uint8_t[]){0x67}, 1, 0},
    {0x54, (uint8_t[]){0x89}, 1, 0},
    {0x55, (uint8_t[]){0xAB}, 1, 0},
    {0x56, (uint8_t[]){0x01}, 1, 0},
    {0x57, (uint8_t[]){0x23}, 1, 0},
    {0x58, (uint8_t[]){0x45}, 1, 0},
    {0x59, (uint8_t[]){0x67}, 1, 0},
    {0x5A, (uint8_t[]){0x89}, 1, 0},
    {0x5B, (uint8_t[]){0xAB}, 1, 0},
    {0x5C, (uint8_t[]){0xCD}, 1, 0},
    {0x5D, (uint8_t[]){0xEF}, 1, 0},
    {0x5E, (uint8_t[]){0x01}, 1, 0},
    {0x5F, (uint8_t[]){0x02}, 1, 0},
    {0x60, (uint8_t[]){0x02}, 1, 0},
    {0x61, (uint8_t[]){0x08}, 1, 0},
    {0x62, (uint8_t[]){0x02}, 1, 0},
    {0x63, (uint8_t[]){0x02}, 1, 0},
    {0x64, (uint8_t[]){0x0A}, 1, 0},
    {0x65, (uint8_t[]){0x15}, 1, 0},
    {0x66, (uint8_t[]){0x14}, 1, 0},
    {0x67, (uint8_t[]){0x11}, 1, 0},
    {0x68, (uint8_t[]){0x10}, 1, 0},
    {0x69, (uint8_t[]){0x0F}, 1, 0},
    {0x6A, (uint8_t[]){0x0E}, 1, 0},
    {0x6B, (uint8_t[]){0x0D}, 1, 0},
    {0x6C, (uint8_t[]){0x0C}, 1, 0},
    {0x6D, (uint8_t[]){0x06}, 1, 0},
    {0x6E, (uint8_t[]){0x02}, 1, 0},
    {0x6F, (uint8_t[]){0x02}, 1, 0},
    {0x70, (uint8_t[]){0x02}, 1, 0},
    {0x71, (uint8_t[]){0x02}, 1, 0},
    {0x72, (uint8_t[]){0x02}, 1, 0},
    {0x73, (uint8_t[]){0x02}, 1, 0},
    {0x74, (uint8_t[]){0x02}, 1, 0},
    {0x75, (uint8_t[]){0x02}, 1, 0},
    {0x76, (uint8_t[]){0x02}, 1, 0},
    {0x77, (uint8_t[]){0x06}, 1, 0},
    {0x78, (uint8_t[]){0x02}, 1, 0},
    {0x79, (uint8_t[]){0x02}, 1, 0},
    {0x7A, (uint8_t[]){0x0A}, 1, 0},
    {0x7B, (uint8_t[]){0x15}, 1, 0},
    {0x7C, (uint8_t[]){0x14}, 1, 0},
    {0x7D, (uint8_t[]){0x10}, 1, 0},
    {0x7E, (uint8_t[]){0x11}, 1, 0},
    {0x7F, (uint8_t[]){0x0C}, 1, 0},
    {0x80, (uint8_t[]){0x0D}, 1, 0},
    {0x81, (uint8_t[]){0x0E}, 1, 0},
    {0x82, (uint8_t[]){0x0F}, 1, 0},
    {0x83, (uint8_t[]){0x08}, 1, 0},
    {0x84, (uint8_t[]){0x02}, 1, 0},
    {0x85, (uint8_t[]){0x02}, 1, 0},
    {0x86, (uint8_t[]){0x02}, 1, 0},
    {0x87, (uint8_t[]){0x02}, 1, 0},
    {0x88, (uint8_t[]){0x02}, 1, 0},
    {0x89, (uint8_t[]){0x02}, 1, 0},
    {0x8A, (uint8_t[]){0x02}, 1, 0},
    {0xFF, (uint8_t[]){0x98, 0x81, 0x04}, 3, 0},
    {0x6C, (uint8_t[]){0x15}, 1, 0},
    {0x6E, (uint8_t[]){0x30}, 1, 0},
    {0x6F, (uint8_t[]){0x37}, 1, 0},
    {0x8D, (uint8_t[]){0x1F}, 1, 0},
    {0x87, (uint8_t[]){0xBA}, 1, 0},
    {0x26, (uint8_t[]){0x76}, 1, 0},
    {0xB2, (uint8_t[]){0xD1}, 1, 0},
    {0xB5, (uint8_t[]){0x07}, 1, 0},
    {0x35, (uint8_t[]){0x17}, 1, 0},
    {0x33, (uint8_t[]){0x14}, 1, 0},
    {0x31, (uint8_t[]){0x75}, 1, 0},
    {0x3A, (uint8_t[]){0x85}, 1, 0},
    {0x3B, (uint8_t[]){0x98}, 1, 0},
    {0x38, (uint8_t[]){0x01}, 1, 0},
    {0x39, (uint8_t[]){0x00}, 1, 0},
    {0x7A, (uint8_t[]){0x10}, 1, 0},
    {0xFF, (uint8_t[]){0x98, 0x81, 0x01}, 3, 0},
    {0xB7, (uint8_t[]){0x03}, 1, 0},
    {0x22, (uint8_t[]){0x0A}, 1, 0},
    {0x31, (uint8_t[]){0x00}, 1, 0},
    {0x50, (uint8_t[]){0xE0}, 1, 0},
    {0x51, (uint8_t[]){0xDB}, 1, 0},
    {0x53, (uint8_t[]){0x50}, 1, 0},
    {0x55, (uint8_t[]){0x50}, 1, 0},
    {0x60, (uint8_t[]){0x28}, 1, 0},
    {0x34, (uint8_t[]){0x01}, 1, 0},
    {0xA0, (uint8_t[]){0x0F}, 1, 0},
    {0xA1, (uint8_t[]){0x19}, 1, 0},
    {0xA2, (uint8_t[]){0x27}, 1, 0},
    {0xA3, (uint8_t[]){0x13}, 1, 0},
    {0xA4, (uint8_t[]){0x16}, 1, 0},
    {0xA5, (uint8_t[]){0x2a}, 1, 0},
    {0xA6, (uint8_t[]){0x1e}, 1, 0},
    {0xA7, (uint8_t[]){0x20}, 1, 0},
    {0xA8, (uint8_t[]){0x8e}, 1, 0},
    {0xA9, (uint8_t[]){0x1C}, 1, 0},
    {0xAA, (uint8_t[]){0x28}, 1, 0},
    {0xAB, (uint8_t[]){0x81}, 1, 0},
    {0xAC, (uint8_t[]){0x1e}, 1, 0},
    {0xAD, (uint8_t[]){0x1d}, 1, 0},
    {0xAE, (uint8_t[]){0x51}, 1, 0},
    {0xAF, (uint8_t[]){0x25}, 1, 0},
    {0xB0, (uint8_t[]){0x29}, 1, 0},
    {0xB1, (uint8_t[]){0x51}, 1, 0},
    {0xB2, (uint8_t[]){0x60}, 1, 0},
    {0xB3, (uint8_t[]){0x3F}, 1, 0},
    {0xC0, (uint8_t[]){0x0f}, 1, 0},
    {0xC1, (uint8_t[]){0x19}, 1, 0},
    {0xC2, (uint8_t[]){0x27}, 1, 0},
    {0xC3, (uint8_t[]){0x13}, 1, 0},
    {0xC4, (uint8_t[]){0x16}, 1, 0},
    {0xC5, (uint8_t[]){0x2a}, 1, 0},
    {0xC6, (uint8_t[]){0x1e}, 1, 0},
    {0xC7, (uint8_t[]){0x20}, 1, 0},
    {0xC8, (uint8_t[]){0x8e}, 1, 0},
    {0xC9, (uint8_t[]){0x1C}, 1, 0},
    {0xCA, (uint8_t[]){0x28}, 1, 0},
    {0xCB, (uint8_t[]){0x81}, 1, 0},
    {0xCC, (uint8_t[]){0x1e}, 1, 0},
    {0xCD, (uint8_t[]){0x1d}, 1, 0},
    {0xCE, (uint8_t[]){0x51}, 1, 0},
    {0xCF, (uint8_t[]){0x25}, 1, 0},
    {0xD0, (uint8_t[]){0x29}, 1, 0},
    {0xD1, (uint8_t[]){0x51}, 1, 0},
    {0xD2, (uint8_t[]){0x60}, 1, 0},
    {0xD3, (uint8_t[]){0x3F}, 1, 0},
    {0xFF, (uint8_t[]){0x98, 0x81, 0x00}, 3, 0},
    {0x35, (uint8_t[]){0x00}, 1, 0},
    {0x11, NULL, 0, 120},
    {0x29, NULL, 0, 0},
};

#define ILI9881C_F070A62_INIT_CMDS_SIZE \
    (sizeof(ili9881c_f070a62_init_cmds) / sizeof(ili9881c_f070a62_init_cmds[0]))

#ifdef __cplusplus
}
#endif
