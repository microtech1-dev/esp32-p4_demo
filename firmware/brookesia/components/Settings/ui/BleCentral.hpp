#pragma once

#include <stddef.h>
#include <stdint.h>

/**
 * BLE central on the P4. The controller is the on-board ESP32-C6, reached with
 * HCI over the same ESP-Hosted SDIO link as Wi-Fi. The C6 has no Classic
 * Bluetooth, so only BLE devices can be found or connected.
 *
 * All functions are non-blocking and may be called from the LVGL thread.
 */
namespace esp_brookesia::apps::ble {

enum class Stack : uint8_t { Off, Starting, Ready, Failed };
enum class Link : uint8_t { None, Connecting, Connected };

struct Device {
    uint8_t bda[6];
    uint8_t addr_type;
    int8_t rssi;
    bool connectable;
    char name[32];
};

struct Status {
    Stack stack;
    Link link;
    bool enabled;          // Bluetooth switch, independent of page visibility
    bool scanning;
    bool connect_failed;   // last attempt to reach `peer` failed
    uint32_t scan_id;      // changes whenever the device list restarts from empty
    size_t device_count;   // the list only grows within one scan_id
    Device peer;           // valid when link != None or connect_failed
};

void enable();             // bring the stack up and show the switch as on, without scanning
void start();              // bring the stack up if needed, then scan
void stop();               // stop scanning and drop the connection
void scan();
void stopScan();
void connect(const Device &device);
void disconnect();         // also cancels a connection attempt
void poll();               // enforces timeouts; call periodically while the page is open
/** Pause only the BLE scan so a Wi-Fi scan or connect can use the C6 radio.
 *  An existing BLE connection stays up. */
void yieldRadio(bool yield);

Status status();
bool getDevice(size_t index, Device &out);

} // namespace esp_brookesia::apps::ble
