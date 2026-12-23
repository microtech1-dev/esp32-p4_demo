#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NET_WIFI_MAX  12

typedef struct {
    char ssid[33];
    int rssi;
    int channel;
    bool secure;
} net_wifi_ap_t;

esp_err_t net_wifi_init(void);
int net_wifi_copy(net_wifi_ap_t *out, int max);
esp_err_t net_wifi_connect(const char *ssid, const char *password);
esp_err_t net_wifi_scan(void);
esp_err_t net_wifi_test(void);
void net_wifi_status(char *buf, size_t len);
void net_wifi_get_ip(char *buf, size_t len);
void net_wifi_get_mac(char *buf, size_t len);
void net_wifi_get_ap_ip(char *buf, size_t len);
bool net_wifi_ready(void);
bool net_wifi_got_ip(void);
bool net_wifi_hosted_busy(void);
bool net_wifi_scanning(void);
bool net_wifi_connecting(void);

#ifdef __cplusplus
}
#endif
