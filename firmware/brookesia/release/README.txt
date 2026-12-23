ESP32-P4 ESP-Brookesia phone demo - dual-chip release
================================================================

Board build : 7-DSI-TOUCH-A (INX 7.0 F070A62-601 / ILI9881C, 800x1280, GT911 touch)
Chips       : ESP32-P4 (host) + ESP32-C6 (ESP-Hosted slave, SDIO Wi-Fi/BT)

**Recommended:** use the two-chip package under complete_firmware/
  (see complete_firmware/README.md)

Build both and refresh the package:
  cd firmware/brookesia && ./build_release.sh

Legacy single-P4 image (this directory):
Chip        : ESP32-P4 only
Flash size  : 16MB
ESP-IDF     : v6.1-dev
Files       : merged-factory.bin  (single 15.9MB image, flash at 0x0)

Image map inside merged-factory.bin
-----------------------------------
0x002000  bootloader.bin
0x009000  partition-table.bin
0x10e000  ota_data_initial.bin
0x120000  esp-brookesia.bin
0xa20000  storage.bin  (SPIFFS UI assets)

Flash the merged image (erase whole flash first)
------------------------------------------------
python -m esptool --chip esp32p4 -b 460800 --before default_reset --after hard_reset \
    erase_flash
python -m esptool --chip esp32p4 -b 460800 --before default_reset --after hard_reset \
    --flash-mode dio --flash-freq 80m --flash-size 16MB write_flash 0x0 merged-factory.bin

Flash the separate images instead
---------------------------------
python -m esptool --chip esp32p4 -b 460800 --before default_reset --after hard_reset \
    write_flash @flash_args
