@echo off
set PORT=%1
if "%PORT%"=="" set PORT=COM4

python -m esptool --chip esp32c6 -p %PORT% -b 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-freq 80m --flash-size detect 0x0 "%~dp0MT-ESP32_P4RASPBERRY_V09_c4_full.bin"
if errorlevel 1 exit /b 1
echo ESP32-C6 flash complete.
