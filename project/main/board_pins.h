/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * ESP32-P4-WIFI6-DEV-KIT-B schematic pin map.
 * Sources:
 *   - Waveshare wiki: https://www.waveshare.com/wiki/ESP32-P4-WIFI6-DEV-KIT
 *   - waveshare/esp32_p4_platform BSP
 *   - Zephyr board description for this kit
 */

#pragma once

#include "driver/gpio.h"
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BOARD_NAME              "ESP32-P4-WIFI6-DEV-KIT-B"
#define BOARD_MCU               "ESP32-P4NRW32"
#define BOARD_WIFI_COPROC       "ESP32-C6 (SDIO Wi-Fi 6 / BLE 5)"
#define BOARD_DISPLAY           "ILI9881C INX7.0 F070A62-601 800x1280 2-lane"

/* -------------------------------------------------------------------------- */
/* I2C0  (onboard pull-ups already present, do not enable internal pull-ups)  */
/* -------------------------------------------------------------------------- */
#define BOARD_I2C_PORT          (I2C_NUM_0)
#define BOARD_I2C_SDA_GPIO      (GPIO_NUM_7)
#define BOARD_I2C_SCL_GPIO      (GPIO_NUM_8)
#define BOARD_I2C_FREQ_HZ       (400000)

#define BOARD_I2C_ADDR_ES8311   (0x18)  /* onboard audio codec */
#define BOARD_I2C_ADDR_GT911    (0x5D)  /* 7" DSI capacitive touch */
#define BOARD_I2C_ADDR_GT911_B  (0x14)  /* GT911 backup address */

/* -------------------------------------------------------------------------- */
/* ES8311 codec + MIC-3729 + NS4150B (schematic Codec / MIC / PA sheets)      */
/* I2C SDA/SCL are GPIO7/GPIO8. Codec CE is a 10k pull-up, not a GPIO.        */
/* MIC-3729 is analog: SELECT to GND, DATA AC-coupled to MIC1P/MIC1N.         */
/* DAC OUTP/OUTN feed the headphone jack and the NS4150B in parallel.         */
/* Jack switch is on PA_CTRL: empty socket grounds GPIO53 (amp off).          */
/* Plug inserted: GPIO53 high, amplifier on, jack and speaker both play.      */
/* -------------------------------------------------------------------------- */
#define BOARD_I2S_DOUT_GPIO     (GPIO_NUM_9)   /* I2S_DSDIN  -> codec DAC */
#define BOARD_I2S_WS_GPIO       (GPIO_NUM_10)  /* I2S_LRCK */
#define BOARD_I2S_DIN_GPIO      (GPIO_NUM_11)  /* I2S_ASDOUT <- codec ADC */
#define BOARD_I2S_BCK_GPIO      (GPIO_NUM_12)  /* I2S_SCLK */
#define BOARD_I2S_MCLK_GPIO     (GPIO_NUM_13)  /* I2S_MCLK */
#define BOARD_PA_CTRL_GPIO      (GPIO_NUM_53)  /* NS4150B CTRL, high = on */

/* -------------------------------------------------------------------------- */
/* MIPI-DSI LCD  INX 7.0 F070A62-601 / ILI9881C  (schematic V09)              */
/* GPIO27 = MIPI_LCD_EN  backlight enable, active high                        */
/* GPIO45 = MIPI_RESET   panel reset, active low                              */
/* TP GT911: SDA=GPIO7 SCL=GPIO8 RST=GPIO23 INT=GPIO21                        */
/* -------------------------------------------------------------------------- */
#define BOARD_LCD_BL_GPIO       (GPIO_NUM_27)
#define BOARD_LCD_RST_GPIO      (GPIO_NUM_45)
#define BOARD_TP_SDA_GPIO       (GPIO_NUM_7)
#define BOARD_TP_SCL_GPIO       (GPIO_NUM_8)
#define BOARD_TP_RST_GPIO       (GPIO_NUM_23)
#define BOARD_TP_INT_GPIO       (GPIO_NUM_21)

#define BOARD_ENABLE_LCD        1
#define BOARD_ENABLE_TOUCH      1
#define BOARD_ENABLE_ETH        1
#define BOARD_ENABLE_USB        1
#define BOARD_ENABLE_WIFI       1
#define BOARD_ENABLE_BT         1
#define BOARD_ENABLE_SD         1
/* Upstream network used by station mode. */
#define BOARD_WIFI_SSID         "mgd12345"
#define BOARD_WIFI_PASS         "mgd12345"
/* Local AP exposed by this board so a phone can discover and connect to it. */
#define BOARD_WIFI_AP_SSID      "MT-ESP32_P4RASPBERRY_V09"
#define BOARD_WIFI_AP_PASS      "mgd12345"
/* Bluetooth runs on the ESP32-C6 controller through ESP-Hosted. The local
 * name identifies this board; the target name is used only for auto-connect. */
#define BOARD_BT_LOCAL_NAME     "ESP32-P4-DEV-KIT-B"
#define BOARD_BT_TARGET_NAME    "mgd12345"
/* ESP32-C6-MINI-1 (schematic "WiFi & BT Module"). One SDIO link carries
 * both Wi-Fi and Bluetooth. CHIP_PU is GPIO54 with a 10k pull-up, active-high.
 * C6 UART (U0TXD/U0RXD) is test points only, not the host bus.
 * C6 module pin 6 is IO6 (chip GPIO6, JTAG MTCK). The Wi-Fi sheet leaves
 * 32 kHz XTAL and that IO unconnected to the P4. P4 GPIO6 is not CHIP_PU
 * and not SD2_CLK/CMD/DAT, so the host must not drive it for Wi-Fi/BT. */
#define BOARD_C6_SDIO_CLK_GPIO  (GPIO_NUM_18)  /* SD2_CLK */
#define BOARD_C6_SDIO_CMD_GPIO  (GPIO_NUM_19)  /* SD2_CMD */
#define BOARD_C6_SDIO_D0_GPIO   (GPIO_NUM_14)  /* SD2_D0 */
#define BOARD_C6_SDIO_D1_GPIO   (GPIO_NUM_15)  /* SD2_D1 */
#define BOARD_C6_SDIO_D2_GPIO   (GPIO_NUM_16)  /* SD2_D2 */
#define BOARD_C6_SDIO_D3_GPIO   (GPIO_NUM_17)  /* SD2_D3 */
#define BOARD_C6_RESET_GPIO     (GPIO_NUM_54)  /* C6_CHIP_PU, active-high */

/* -------------------------------------------------------------------------- */
/* Ethernet  IP101GRI RMII (PHY IC sheet + ESP32-P4X GPIO sheet).             */
/* PHY 25 MHz crystal -> 50 MHz on pin 14 50M_CLKO, tied to pin 10 CLKI and   */
/* ESP32 GPIO50. EMAC is clock input. MII-only pads are NC (TXD2/3, RXD2/3,   */
/* TXER, RXER, COL, CRS). LED0/PHY_AD0 strap = address 1.                     */
/* GPIO35 is RMII TXD1 only. Do not share it with BOOT.                       */
/* -------------------------------------------------------------------------- */
#define BOARD_ETH_MDC_GPIO      (GPIO_NUM_31)  /* PHY pin 22 MDC */
#define BOARD_ETH_MDIO_GPIO     (GPIO_NUM_52)  /* PHY pin 23 MDIO */
#define BOARD_ETH_PHY_RST_GPIO  (GPIO_NUM_51)  /* PHY pin 32 RESET_N, active low */
#define BOARD_ETH_PHY_ADDR      (1)            /* LED0/PHY_AD0 strap */
#define BOARD_ETH_RMII_CLK_GPIO (GPIO_NUM_50)  /* PHY pin 14 50M_CLKO / pin 10 CLKI */
#define BOARD_ETH_TX_EN_GPIO    (GPIO_NUM_49)  /* PHY pin 7  TXEN */
#define BOARD_ETH_TXD0_GPIO     (GPIO_NUM_34)  /* PHY pin 9  TXD0 */
#define BOARD_ETH_TXD1_GPIO     (GPIO_NUM_35)  /* PHY pin 8  TXD1 */
#define BOARD_ETH_CRS_DV_GPIO   (GPIO_NUM_28)  /* PHY pin 21 CRS_DV */
#define BOARD_ETH_RXD0_GPIO     (GPIO_NUM_29)  /* PHY pin 18 RXD0 */
#define BOARD_ETH_RXD1_GPIO     (GPIO_NUM_30)  /* PHY pin 17 RXD1 */

/* -------------------------------------------------------------------------- */
/* microSD  SDMMC slot 0 IOMUX (TRM GPIO39-48). Slot 1 is the C6.             */
/* VDD_IO_5 / card IO from on-chip LDO_VO4. AO3401 gate is GPIO45 (also LCD   */
/* reset): after the panel pulse, that pad is released so the card can power. */
/* Never 8-bit — D4 would steal GPIO45.                                       */
/* -------------------------------------------------------------------------- */
#define BOARD_SD_D0_GPIO        (GPIO_NUM_39)
#define BOARD_SD_D1_GPIO        (GPIO_NUM_40)
#define BOARD_SD_D2_GPIO        (GPIO_NUM_41)
#define BOARD_SD_D3_GPIO        (GPIO_NUM_42)
#define BOARD_SD_CLK_GPIO       (GPIO_NUM_43)
#define BOARD_SD_CMD_GPIO       (GPIO_NUM_44)

#ifdef __cplusplus
}
#endif
