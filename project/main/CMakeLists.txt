idf_component_register(SRCS
                        "main.c"
                        "lcd_mipi.c"
                        "lvgl_port.c"
                        "ui_home.c"
                        "tp_gt911.c"
                        "net_eth.c"
                        "usb_ports.c"
                        "sd_card.c"
                        "audio_codec.c"
                        "audio_spk.c"
                        "audio_mic.c"
                        "audio_hp.c"
                        "net_wifi.c"
                        "net_bt.c"
                    INCLUDE_DIRS "."
                    PRIV_REQUIRES
                        esp_lcd
                        esp_lcd_ili9881c
                        spi_flash
                        esp_psram
                        esp_driver_gpio
                        esp_driver_i2c
                        esp_timer
                        esp_hw_support
                        esp_mm
                        esp_eth
                        esp_netif
                        esp_event
                        nvs_flash
                        esp_partition
                        usb
                        fatfs
                        sdmmc
                        esp_driver_sdmmc
                        esp_driver_i2s
                        wear_levelling
                        esp_wifi
                        esp_hosted
                        bt
                        lwip)

# sample-3s.wav is linked into the app image (.rodata).
target_add_binary_data(${COMPONENT_LIB}
                       "${CMAKE_CURRENT_LIST_DIR}/../sample-3s.wav"
                       BINARY
                       RENAME_TO sample_3s_wav)
