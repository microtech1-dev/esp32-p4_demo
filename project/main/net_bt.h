#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NET_BT_MAX  12

typedef struct {
    char name[32];
    char addr[18];
    int rssi;
    uint8_t bda[6];
    uint8_t addr_type;
    bool classic;
} net_bt_dev_t;

esp_err_t net_bt_init(void);
int net_bt_copy(net_bt_dev_t *out, int max);
esp_err_t net_bt_pair(int index);
esp_err_t net_bt_test(void);
/* Pause BLE inquiry while Wi-Fi scans. Advertising and BLE links stay up. */
void net_bt_yield_radio(bool yield);
void net_bt_status(char *buf, size_t len);
void net_bt_get_name(char *buf, size_t len);
void net_bt_get_mac(char *buf, size_t len);
bool net_bt_ready(void);
bool net_bt_connected(void);

#ifdef __cplusplus
}
#endif
