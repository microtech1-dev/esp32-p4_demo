@echo off
setlocal
set PORT=%1
if "%PORT%"=="" set PORT=COM3
set DIR=%~dp0
python -m esptool --chip esp32p4 -p %PORT% -b 460800 ^
  --before default-reset --after hard-reset write-flash ^
  --flash-mode dio --flash-freq 80m --flash-size 16MB ^
  0x0 "%DIR%ESP32_P4_WIFI6_DEV_KIT_B_brookesia_p4_full.bin"