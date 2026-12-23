# ESP32-P4-WIFI6-DEV-KIT-B 入门工程

MIPI-DSI **ILI9881C / INX 7.0 F070A62-601**，800×1280，2-lane。触摸 **GT911**。以太网 IP101 RMII。USB 2.0 Host（四口叠插）。

引脚来自 **MT-ESP32-P4RASPBERRY-V09**：

| 信号 | GPIO | 说明 |
| --- | --- | --- |
| MIPI_LCD_EN | 27 | 背光使能，高电平有效 |
| MIPI_RESET | 45 | 屏复位，低有效 |
| DSI | 2-lane | DATA0 / CLK / DATA1 |
| TP SDA/SCL/RST/INT | 7 / 8 / 23 / 6 | GT911 |
| ETH MDC/MDIO/RST/CLK | 31 / 52 / 51 / 50 | IP101 RMII |
| USB | HS OTG | 四口叠插 Hub |

初始化序列来自厂商脚本 `ILI9881C_INX7.0_F070A62-601 gamma2.2 2-lane`。桌面应用页左上角 Back，底部导航栏 Home/Back 始终可回主页。触摸无鼠标指针。网口 DHCP，USB Host 枚举四口设备。

```bash
cd /home/lys/esp32/ESP32-P4-WIFI6-DEV-KIT-B/ESP32-P4-Platform-main/project
. $HOME/esp-idf/export.sh
idf.py build
idf.py -p /dev/ttyACM0 erase-flash flash monitor
```

成功时应看到 `ILI9881C`、`GT911 ready`、`IP101 RMII ready`、`USB2.0 HS host ready`。Flash 仍为 DIO，分区表 `0x8000`。 GPIO35 为 RMII TXD1，不再作 BOOT 中断。

## Bluetooth

ESP32-P4 运行 Bluedroid Host，ESP32-C6 通过 SDIO 运行 BLE Controller。主板本地名称为
`ESP32-P4-DEV-KIT-B`，默认自动连接广播名称为 `mgd12345` 的 BLE 外设；扫描页也可点选
任意已发现设备进行连接。主板同时提供 BLE Peripheral/GATT Server，并用兼容手机的
Legacy ADV_IND 广播；请使用 LightBlue 或 nRF Connect 连接。

Wi-Fi 使用 APSTA 模式：STA 连接上游 `mgd12345`，同时提供本地 AP
`MT-ESP32_P4RASPBERRY_V09`（密码 `mgd12345`，地址 `192.168.4.1`）。

若 C6 中不是匹配的 ESP-Hosted 从机固件，P4 端蓝牙无法工作。C6 固件需要通过 C6
独立串口烧录：

```bash
cd managed_components/espressif__esp_hosted/slave
. $HOME/esp-idf/export.sh
idf.py set-target esp32c6
idf.py build
idf.py -p <C6_UART_PORT> flash
```
