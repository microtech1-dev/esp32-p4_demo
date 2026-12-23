C6 (ESP32-C6) co-processor firmware for the ESP-Brookesia build
==============================================================

Status: BLOCKED - esp_hosted 1.4.7 (the version brookesia depends on)
        cannot be built with the ESP-IDF 6.1 installed on this machine.

Why
---
firmware/brookesia/managed_components/espressif__esp_hosted  = 1.4.7  (IDF 5.x era)
project/managed_components/espressif__esp_hosted             = 2.12.13 (IDF 6.x ready)

`slave/` of 1.4.7 uses esp_wifi types that ESP-IDF 6.1 removed:
  * ESP_IF_WIFI_STA / ESP_IF_WIFI_AP        (interface enum replaced)
  * WIFI_VHT_STA_CONFIG_* bitmasks          (VHT fields dropped)
  * wifi_sta_config_t.reserved              (renamed to reserved1)
  * soc/sdio_slave_periph.h                 (moved to hal/sdio_slave_periph.h)

Partial IDF-6 preparation has been applied to the vendored slave project
(COMPONENTS list, sdio header include), but the esp_wifi RPC mapping still
needs a real port.  Do not flash the 2.12.13 slave firmware that lives in
project/ tree: host 1.4.7 and slave 2.12.13 have incompatible RPC protocol
versions.

Option A - build the matching slave with ESP-IDF 5.x (recommended)
-------------------------------------------------------------------
  # install ESP-IDF v5.5 next to the others, then:
  export IDF_PATH=$HOME/esp-idf-v5.5          # or wherever v5.5 lives
  cd firmware/brookesia/managed_components/espressif__esp_hosted/slave
  . $IDF_PATH/export.sh
  idf.py set-target esp32c6
  idf.py build

  Produces (4MB flash, two-OTA layout):
    build/bootloader/bootloader.bin          @0x0
    build/partition_table/partition-table.bin @0x8000
    build/ota_data_initial.bin               @0xd000
    build/network_adapter.bin                @0x10000

  Merge into one image:
    esptool --chip esp32c6 merge-bin -o network_adapter_c6_merged.bin \
      --flash-mode dio --flash-freq 80m --flash-size 4MB \
      0x0 build/bootloader/bootloader.bin \
      0x8000 build/partition_table/partition-table.bin \
      0xd000 build/ota_data_initial.bin \
      0x10000 build/network_adapter.bin

Option B - align brookesia to esp_hosted 2.12.13 (same as project/)
-------------------------------------------------------------------
  Then the already built firmware can be reused:
    project/managed_components/espressif__esp_hosted/slave/build/network_adapter.bin
    project/managed_components/espressif__esp_hosted/slave/build/network_adapter_8MB_merged.bin

  This requires updating firmware/brookesia/main/idf_component.yml
  (esp_hosted + esp_wifi_remote) and re-validating the WiFi/BT code paths.

Note
----
Retail ESP32-P4-WIFI6-DEV-KIT-B boards ship with a matching C6 firmware
already programmed, so the P4 image alone is normally enough.
