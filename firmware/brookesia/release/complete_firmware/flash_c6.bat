@echo off
setlocal
set PORT=%1
if "%PORT%"=="" set PORT=COM4
set DIR=%~dp0
python -m esptool --chip esp32c6 -p %PORT% -b 460800 ^
  --before default-reset --after hard-reset write-flash ^
  --flash-mode dio --flash-freq 80m --flash-size 4MB ^
  0x0 "%DIR%ESP32_P4_WIFI6_DEV_KIT_B_brookesia_c6_full.bin"