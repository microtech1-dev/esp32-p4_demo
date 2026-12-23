/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * ESP32-P4-WIFI6-DEV-KIT-B bring-up demo.
 *
 * LCD: ILI9881C MIPI-DSI + LVGL Android-style home UI.
 * TP:  GT911 on I2C0 (SDA7 SCL8 RST23 INT6). Also:
 *   - prints SoC / flash / PSRAM identity
 *   - holds the speaker amplifier off (GPIO53)
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>

#include "board_pins.h"
#include "driver/gpio.h"
#if BOARD_ENABLE_LCD
#include "lcd_mipi.h"
#include "lvgl_port.h"
#include "ui_home.h"
#endif
#if BOARD_ENABLE_TOUCH
#include "tp_gt911.h"
#endif
#if BOARD_ENABLE_ETH
#include "net_eth.h"
#endif
#if BOARD_ENABLE_USB
#include "usb_ports.h"
#endif
#include "audio_codec.h"
#include "audio_mic.h"
#include "net_bt.h"
#include "net_wifi.h"
#include "sd_card.h"
#include "esp_chip_info.h"
#include "esp_event.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_partition.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "devkit_b";

#define HEARTBEAT_PERIOD_MS         (5000)

static void print_banner(void)
{
    printf("\n");
    printf("========================================\n");
    printf(" %s\n", BOARD_NAME);
    printf(" ESP32-P4 schematic bring-up\n");
    printf("========================================\n");
    printf("MCU          : %s\n", BOARD_MCU);
    printf("Wireless     : %s\n", BOARD_WIFI_COPROC);
    printf("Kit display  : %s\n", BOARD_DISPLAY);
    printf("IDF target   : %s\n", CONFIG_IDF_TARGET);
    printf("LCD/TP       : LCD=%d  TP=%d\n", BOARD_ENABLE_LCD, BOARD_ENABLE_TOUCH);
    printf("\n");
    printf("Active pins:\n");
    printf("  PA    GPIO%d held low (amplifier off)\n", BOARD_PA_CTRL_GPIO);
#if BOARD_ENABLE_LCD
    printf("  LCD   RST=GPIO%d  BL_EN=GPIO%d  800x1280 2-lane ILI9881C\n",
           BOARD_LCD_RST_GPIO, BOARD_LCD_BL_GPIO);
#else
    printf("  LCD   BL GPIO%d held low (panel off)\n", BOARD_LCD_BL_GPIO);
#endif
#if BOARD_ENABLE_TOUCH
    printf("  TP    GT911 SDA=GPIO%d SCL=GPIO%d RST=GPIO%d INT=GPIO%d\n",
           BOARD_TP_SDA_GPIO, BOARD_TP_SCL_GPIO, BOARD_TP_RST_GPIO, BOARD_TP_INT_GPIO);
#endif
#if BOARD_ENABLE_ETH
    printf("  ETH   IP101GRI RMII  MDC=%d MDIO=%d RST=%d CLK_IN=%d\n",
           BOARD_ETH_MDC_GPIO, BOARD_ETH_MDIO_GPIO, BOARD_ETH_PHY_RST_GPIO,
           BOARD_ETH_RMII_CLK_GPIO);
    printf("        TXEN=%d TXD=%d/%d CRS_DV=%d RXD=%d/%d  PHY_ADDR=%d\n",
           BOARD_ETH_TX_EN_GPIO, BOARD_ETH_TXD0_GPIO, BOARD_ETH_TXD1_GPIO,
           BOARD_ETH_CRS_DV_GPIO, BOARD_ETH_RXD0_GPIO, BOARD_ETH_RXD1_GPIO,
           BOARD_ETH_PHY_ADDR);
#endif
    printf("\n");
}

static void print_chip_info(void)
{
    esp_chip_info_t chip_info;
    uint32_t flash_size = 0;

    esp_chip_info(&chip_info);
    printf("CPU cores    : %d\n", chip_info.cores);
    printf("Revision     : v%d.%d\n", chip_info.revision / 100, chip_info.revision % 100);

    if (esp_flash_get_size(NULL, &flash_size) == ESP_OK) {
        printf("Flash        : %" PRIu32 " MB\n", flash_size / (1024U * 1024U));
    } else {
        ESP_LOGW(TAG, "failed to read flash size");
    }

    if (esp_psram_is_initialized()) {
        printf("PSRAM        : initialized, free=%u bytes\n",
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    } else {
        printf("PSRAM        : not initialized\n");
    }

    printf("Internal heap: %u bytes free\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    printf("\n");
}

static void print_flash_map(void)
{
    printf("========================================\n");
    printf(" Flash  16 MB  DIO  80 MHz\n");
    printf("========================================\n");
    printf(" Address    Size      What to flash\n");
    printf(" 0x00002000 24 KB     bootloader.bin        (window 0x2000-0x7FFF)\n");
    printf(" 0x00008000  4 KB     partition-table.bin   (must stay at 0x8000)\n");
    printf(" 0x00009000 24 KB     nvs                   (runtime, do not flash)\n");
    printf(" 0x0000F000  4 KB     phy_init              (runtime, do not flash)\n");
    printf(" 0x00010000  4 MB     esp32p4_devkit_b.bin  factory app\n");
    printf(" 0x00410000  1 MB     storage FAT /firmware (first mount formats)\n");
    printf("\n");
    printf(" esptool --chip esp32p4 write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m\n");
    printf("   0x2000  build/bootloader/bootloader.bin\n");
    printf("   0x8000  build/partition_table/partition-table.bin\n");
    printf("   0x10000 build/esp32p4_devkit_b.bin\n");
    printf("\n");

    esp_partition_iterator_t it =
        esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, NULL);
    printf(" Table on chip:\n");
    while (it != NULL) {
        const esp_partition_t *p = esp_partition_get(it);
        printf("  0x%06" PRIx32 "  %7" PRIu32 " KB  %s\n",
               p->address, p->size / 1024U, p->label);
        it = esp_partition_next(it);
    }
    printf("\n");
}

static void pa_hold_off(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BOARD_PA_CTRL_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
    ESP_ERROR_CHECK(gpio_set_level(BOARD_PA_CTRL_GPIO, 0));
    ESP_LOGI(TAG, "PA_Ctrl GPIO%d = 0 (speaker amplifier off)", BOARD_PA_CTRL_GPIO);
}

static void lcd_hold_off(void)
{
#if BOARD_ENABLE_LCD
    return;
#else
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BOARD_LCD_BL_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
    ESP_ERROR_CHECK(gpio_set_level(BOARD_LCD_BL_GPIO, 0));
    ESP_LOGI(TAG, "LCD BL GPIO%d = 0 (panel backlight off)", BOARD_LCD_BL_GPIO);
#endif
}

static void periph_start(const char *name, esp_err_t err)
{
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "%s init failed: %s", name, esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "%s ready", name);
    }
}

static void periph_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "periph task on core %d  heap_int=%u",
             xPortGetCoreID(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

#if BOARD_ENABLE_WIFI
    /* Schematic: C6_CHIP_PU is GPIO54 with a 10k pull-up, so the module
     * stays out of reset until Hosted pulses it. Do not claim that pad
     * here. Slot 1 must own SDMMC before Ethernet and the microSD slot. */
    periph_start("wifi", net_wifi_init());
    vTaskDelay(pdMS_TO_TICKS(20));
#else
    ESP_LOGI(TAG, "wifi disabled");
#endif
#if BOARD_ENABLE_BT
    periph_start("bluetooth", net_bt_init());
    vTaskDelay(pdMS_TO_TICKS(20));
#else
    ESP_LOGI(TAG, "bluetooth disabled");
#endif
#if BOARD_ENABLE_ETH
    periph_start("ethernet", net_eth_init());
    vTaskDelay(pdMS_TO_TICKS(20));
#endif
#if BOARD_ENABLE_USB
    periph_start("usb", usb_ports_init());
    vTaskDelay(pdMS_TO_TICKS(20));
#endif
    periph_start("audio", audio_codec_init());
    esp_err_t mic_err = audio_mic_init();
    if (mic_err != ESP_OK) {
        ESP_LOGW(TAG, "firmware filesystem: %s", esp_err_to_name(mic_err));
    }
    vTaskDelay(pdMS_TO_TICKS(20));
#if BOARD_ENABLE_SD
    periph_start("sd", sd_card_init());
#else
    ESP_LOGI(TAG, "sd disabled");
#endif

    ESP_LOGI(TAG, "periph done  heap_int=%u  heap_psram=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    vTaskDelete(NULL);
}

void app_main(void)
{
    print_banner();
    print_chip_info();
    print_flash_map();

    pa_hold_off();
    lcd_hold_off();

    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    /* A card inserted before power-on back-powers the SDMMC IO domain
     * until LDO4 is on. Do that before the panel reset, or MIPI init
     * never finishes and the UI stays down. */
#if BOARD_ENABLE_SD
    (void)sd_card_prepare();
#endif

    /* MIPI-DSI must start on this core (app_main / CPU0), same as
     * examples/esp-idf/14_lvgl_demo_v9. Init on CPU1 hangs: the panel
     * framebuffer is allocated, LVGL never runs, peripherals stay at 0. */
#if BOARD_ENABLE_LCD
    ESP_LOGI(TAG, "lcd init on core %d", xPortGetCoreID());
    ESP_ERROR_CHECK(lcd_mipi_init());
    ESP_ERROR_CHECK(lvgl_port_init(lcd_mipi_get_panel()));
    /* Build the home screen before the LVGL task exists so it cannot
     * steal the lock or start a flush of an empty frame. */
    if (lvgl_port_lock(-1)) {
        ui_home_create();
        lvgl_port_unlock();
    }
    ESP_ERROR_CHECK(lvgl_port_start());
    vTaskDelay(pdMS_TO_TICKS(200));
    lvgl_port_refresh();
    vTaskDelay(pdMS_TO_TICKS(50));
    ESP_ERROR_CHECK(lcd_mipi_backlight_on());
    ESP_LOGI(TAG, "home UI on screen");
#endif
#if BOARD_ENABLE_TOUCH
    esp_err_t tp_err = tp_gt911_init();
    if (tp_err == ESP_OK) {
        ESP_ERROR_CHECK(lvgl_port_add_touch(tp_gt911_get_handle()));
    } else {
        ESP_LOGE(TAG, "GT911 init failed: %s (display continues without touch)",
                 esp_err_to_name(tp_err));
    }
#endif

    if (xTaskCreatePinnedToCore(periph_task, "periph", 12288, NULL, 2, NULL, 0) != pdPASS) {
        ESP_LOGE(TAG, "periph task create failed");
    }

    printf("Display on core 0 then LVGL on core 1. Peripherals on core 0.\n");
    printf("Flash: 0x2000 boot / 0x8000 table / 0x10000 app 4MB / 0x410000 storage 1MB  DIO.\n\n");

    while (true) {
        char ip[16] = "-";
        int usb_n = 0;
        sd_card_info_t sd = {0};
        sd_card_get_info(&sd);
#if BOARD_ENABLE_ETH
        net_eth_get_ip(ip, sizeof(ip));
        if (net_eth_got_ip()) {
            ESP_LOGI(TAG, "IP address %s", ip);
        }
#endif
#if BOARD_ENABLE_USB
        usb_port_dev_t ports[USB_PORT_SLOTS];
        usb_ports_snapshot(ports, &usb_n);
#endif
        char wip[16] = "-";
        char wmac[18] = "--";
        char bmac[18] = "--";
#if BOARD_ENABLE_WIFI
        net_wifi_get_ip(wip, sizeof(wip));
        net_wifi_get_mac(wmac, sizeof(wmac));
#endif
#if BOARD_ENABLE_BT
        net_bt_get_mac(bmac, sizeof(bmac));
#endif
        ESP_LOGI(TAG, "alive  heap_int=%u  heap_psram=%u  eth=%d ip=%s rx=%lu tx=%lu usb=%d sd=%d wifi=%s wmac=%s bt=%d bmac=%s",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
#if BOARD_ENABLE_ETH
                 net_eth_link_up() ? 1 : 0,
#else
                 0,
#endif
                 ip,
#if BOARD_ENABLE_ETH
                 (unsigned long)net_eth_rx_frames(),
                 (unsigned long)net_eth_tx_frames(),
#else
                 0UL,
                 0UL,
#endif
                 usb_n, sd.mounted ? 1 : 0, wip, wmac,
#if BOARD_ENABLE_BT
                 net_bt_connected() ? 1 : 0
#else
                 0
#endif
                 , bmac);
        vTaskDelay(pdMS_TO_TICKS(HEARTBEAT_PERIOD_MS));
    }
}
