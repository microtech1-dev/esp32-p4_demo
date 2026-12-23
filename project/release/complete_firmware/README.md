# ESP32-P4-WIFI6-DEV-KIT-B 完整固件包

本固件包包含两颗芯片的固件，必须分别烧录：

- `MT-ESP32_P4RASPBERRY_V09_p4_full.bin`：ESP32-P4 主程序
- `MT-ESP32_P4RASPBERRY_V09_c4_full.bin`：ESP32-C6 ESP-Hosted 从机

> 文件名按发布要求使用 `c4`，固件目标芯片实际仍为 ESP32-C6。

## Linux

```bash
./flash_p4.sh /dev/ttyACM0
./flash_c6.sh /dev/ttyUSB0
```

串口名称请按实际设备修改。C6 使用其独立 UART/USB 串口，不能从 P4 的串口烧录。

## Windows

```bat
flash_p4.bat COM3
flash_c6.bat COM4
```

## 固件信息

- P4：ESP32-P4，DIO，80 MHz，16 MB，合并镜像从 `0x0` 烧录
- C6：ESP32-C6，DIO，80 MHz，8 MB，合并镜像从 `0x0` 烧录
- 主板蓝牙名称：`ESP32-P4-DEV-KIT-B`
- 默认自动连接目标：`mgd12345`
- 主板 Wi-Fi AP：`MT-ESP32_P4RASPBERRY_V09`
- Wi-Fi AP 密码：`mgd12345`，默认地址：`192.168.4.1`
- C6 已启用 Wi-Fi/BLE 软件共存。Wi-Fi STA 拿到 IP 后与 BLE 广播/连接同时保持；仅在 Wi-Fi 扫 AP 时暂停 BLE 扫描，不停广播、不断开已建立的 BLE 连接。BLE 扫描占空比约 20%，重复广播在从机侧按 2 秒刷新，避免灌满与 Wi-Fi 共用的 SDIO
- Ethernet/Wi-Fi 获取 IP 后立即同步 CST(UTC+8) 时间，支持三个 NTP 服务器和自动重试

主板同时运行 BLE Central 与 Peripheral，并以兼容手机的 Legacy ADV_IND 广播。
iPhone/Android 系统蓝牙设置可能过滤 BLE-only 设备，请使用 LightBlue 或 nRF Connect
扫描并连接 `ESP32-P4-DEV-KIT-B`。

烧录后先确认 C6 的 ESP-Hosted 链路正常，再由 P4 初始化 Wi-Fi 和 Bluetooth。
文件完整性见 `SHA256SUMS.txt`。
