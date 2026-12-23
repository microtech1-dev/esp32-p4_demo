#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t net_eth_init(void);
bool net_eth_link_up(void);
bool net_eth_got_ip(void);
void net_eth_get_ip(char *buf, size_t len);
void net_eth_get_mask(char *buf, size_t len);
void net_eth_get_gw(char *buf, size_t len);
void net_eth_get_dns(char *buf, size_t len);
void net_eth_get_mac(char *buf, size_t len);
void net_eth_get_speed(char *buf, size_t len);
void net_eth_get_summary(char *buf, size_t len);
uint32_t net_eth_rx_frames(void);
uint32_t net_eth_tx_frames(void);

#ifdef __cplusplus
}
#endif
