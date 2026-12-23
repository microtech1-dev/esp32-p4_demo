/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Onboard IP101GRI, RMII. GPIO35 is TXD1 only (not BOOT).
 * Do not call gpio_reset_pin on TXD1 — that enables a pull-up and holds
 * RMII TXD1 high so the switch drops every TX frame.
 * Glue owns DHCP: stop the START-time Discover, start once after link-up.
 */

#include "net_eth.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_rom_gpio.h"
#include "esp_eth.h"
#include "esp_eth_driver.h"
#include "esp_eth_mac_esp.h"
#include "esp_eth_netif_glue.h"
#include "esp_eth_phy.h"
#include "esp_eth_phy_ip101.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "net_eth";

static esp_eth_handle_t s_eth;
static esp_netif_t *s_netif;
static bool s_link_up;
static bool s_got_ip;
static char s_ip[16] = "0.0.0.0";
static char s_mask[16] = "0.0.0.0";
static char s_gw[16] = "0.0.0.0";
static char s_mac[18] = "--:--:--:--:--:--";
static char s_speed[16] = " ";
static char s_dns[16] = "0.0.0.0";
static volatile uint32_t s_rx_frames;
static volatile uint32_t s_tx_frames;
static volatile uint32_t s_rx_dhcp;
static uint8_t s_rx_log_left = 8;
static uint8_t s_tx_log_left = 4;

static void copy_ip(char *dst, size_t len, const esp_ip4_addr_t *addr)
{
    snprintf(dst, len, IPSTR, IP2STR(addr));
}

static void clear_ip(void)
{
    s_got_ip = false;
    snprintf(s_ip, sizeof(s_ip), "0.0.0.0");
    snprintf(s_mask, sizeof(s_mask), "0.0.0.0");
    snprintf(s_gw, sizeof(s_gw), "0.0.0.0");
    snprintf(s_dns, sizeof(s_dns), "0.0.0.0");
}

static void publish_ip(const esp_netif_ip_info_t *info)
{
    copy_ip(s_ip, sizeof(s_ip), &info->ip);
    copy_ip(s_mask, sizeof(s_mask), &info->netmask);
    copy_ip(s_gw, sizeof(s_gw), &info->gw);
    esp_netif_dns_info_t dns = {0};
    if (s_netif && esp_netif_get_dns_info(s_netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK) {
        copy_ip(s_dns, sizeof(s_dns), &dns.ip.u_addr.ip4);
    }
    uint32_t bcast = info->ip.addr | ~info->netmask.addr;
    esp_ip4_addr_t bcast_addr = {.addr = bcast};
    char bcast_s[16];
    copy_ip(bcast_s, sizeof(bcast_s), &bcast_addr);
    s_got_ip = true;
    ESP_LOGI(TAG, "inet addr=%s mask=%s gw=%s dns=%s bcast=%s mac=%s",
             s_ip, s_mask, s_gw, s_dns, bcast_s, s_mac);
}

static void poll_ip(void)
{
    if (s_netif == NULL || !s_link_up) {
        return;
    }
    esp_netif_ip_info_t info;
    if (esp_netif_get_ip_info(s_netif, &info) != ESP_OK || info.ip.addr == 0) {
        return;
    }
    if (!s_got_ip) {
        publish_ip(&info);
    }
}

/* GPIO35 is RMII TXD1. Unhold and drop the boot pull-up. Do not gpio_reset_pin
 * — that function turns the pull-up back on. */
static void eth_release_txd1(void)
{
    gpio_num_t pin = BOARD_ETH_TXD1_GPIO;
    esp_rom_gpio_pad_unhold((uint32_t)pin);
    gpio_hold_dis(pin);
    gpio_pullup_dis(pin);
    gpio_pulldown_dis(pin);
}

static void eth_open_rx(esp_eth_handle_t hdl)
{
    bool on = true;
    esp_err_t err = esp_eth_ioctl(hdl, ETH_CMD_S_PROMISCUOUS, &on);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "promiscuous: %s", esp_err_to_name(err));
    }
    err = esp_eth_ioctl(hdl, ETH_CMD_S_ALL_MULTICAST, &on);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "all-multicast: %s", esp_err_to_name(err));
    }
}

static uint8_t dhcp_msg_type(const uint8_t *bootp, uint32_t blen)
{
    if (blen < 241) {
        return 0;
    }
    uint32_t i = 240;
    while (i + 1 < blen) {
        uint8_t opt = bootp[i++];
        if (opt == 0xff) {
            break;
        }
        if (opt == 0) {
            continue;
        }
        if (i >= blen) {
            break;
        }
        uint8_t n = bootp[i++];
        if (opt == 53 && n >= 1 && i < blen) {
            return bootp[i];
        }
        i += n;
    }
    return 0;
}

static void classify_rx(const uint8_t *b, uint32_t len)
{
    if (b == NULL || len < 14) {
        return;
    }
    uint16_t et = ((uint16_t)b[12] << 8) | b[13];
    if (s_rx_log_left) {
        s_rx_log_left--;
        ESP_LOGI(TAG, "RX dst=%02x:%02x:%02x:%02x:%02x:%02x et=%04x len=%lu",
                 b[0], b[1], b[2], b[3], b[4], b[5], et, (unsigned long)len);
    }
    if (len < 42 || et != 0x0800) {
        return;
    }
    uint8_t ihl = (uint8_t)((b[14] & 0x0f) * 4);
    if (len < 14u + ihl + 8u) {
        return;
    }
    if (b[14 + 9] != 17) {
        return;
    }
    const uint8_t *udp = b + 14 + ihl;
    uint16_t sp = ((uint16_t)udp[0] << 8) | udp[1];
    uint16_t dp = ((uint16_t)udp[2] << 8) | udp[3];
    if (sp != 67 && sp != 68 && dp != 67 && dp != 68) {
        return;
    }
    s_rx_dhcp++;
    const uint8_t *bootp = udp + 8;
    uint32_t blen = len - (uint32_t)(bootp - b);
    uint8_t type = dhcp_msg_type(bootp, blen);
    ESP_LOGI(TAG, "DHCP RX type=%u len=%lu", type, (unsigned long)len);
}

static esp_err_t eth_rx_count(esp_eth_handle_t hdl, uint8_t *buffer, uint32_t length,
                              void *priv, void *info)
{
    (void)hdl;
    (void)info;
    s_rx_frames++;
    classify_rx(buffer, length);
    return esp_netif_receive((esp_netif_t *)priv, buffer, length, NULL);
}

static esp_err_t eth_tx_count(void *h, void *buffer, size_t len)
{
    const uint8_t *b = (const uint8_t *)buffer;
    s_tx_frames++;
    if (s_tx_log_left && b != NULL && len >= 14) {
        s_tx_log_left--;
        uint16_t et = ((uint16_t)b[12] << 8) | b[13];
        ESP_LOGI(TAG, "TX dst=%02x:%02x:%02x:%02x:%02x:%02x et=%04x len=%u",
                 b[0], b[1], b[2], b[3], b[4], b[5], et, (unsigned)len);
    }
    return esp_eth_transmit((esp_eth_handle_t)h, buffer, len);
}

static void eth_free_rx(void *h, void *buffer)
{
    (void)h;
    free(buffer);
}

static esp_err_t eth_mac_filter(void *h, const uint8_t *mac, size_t mac_len, bool add)
{
    if (mac_len != 6) {
        return ESP_ERR_INVALID_ARG;
    }
    return esp_eth_ioctl((esp_eth_handle_t)h,
                         add ? ETH_CMD_ADD_MAC_FILTER : ETH_CMD_DEL_MAC_FILTER,
                         (void *)mac);
}

static void eth_event_handler(void *arg, esp_event_base_t event_base,
                              int32_t event_id, void *event_data)
{
    (void)arg;
    (void)event_base;
    uint8_t mac_addr[6] = {0};
    esp_eth_handle_t eth_handle = *(esp_eth_handle_t *)event_data;

    switch (event_id) {
    case ETHERNET_EVENT_CONNECTED:
        s_link_up = true;
        esp_eth_ioctl(eth_handle, ETH_CMD_G_MAC_ADDR, mac_addr);
        snprintf(s_mac, sizeof(s_mac), "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac_addr[0], mac_addr[1], mac_addr[2],
                 mac_addr[3], mac_addr[4], mac_addr[5]);
        {
            eth_speed_t speed = ETH_SPEED_100M;
            eth_duplex_t duplex = ETH_DUPLEX_FULL;
            esp_eth_ioctl(eth_handle, ETH_CMD_G_SPEED, &speed);
            esp_eth_ioctl(eth_handle, ETH_CMD_G_DUPLEX_MODE, &duplex);
            snprintf(s_speed, sizeof(s_speed), "%s %s",
                     speed == ETH_SPEED_10M ? "10M" : "100M",
                     duplex == ETH_DUPLEX_HALF ? "half" : "full");
        }
        ESP_LOGI(TAG, "link up  %s  %s", s_mac, s_speed);
        eth_open_rx(eth_handle);
        if (s_netif) {
            /* Glue already started DHCP on START (no cable yet). One fresh
             * Discover after link-up, same xid until the Offer arrives. */
            esp_err_t err = esp_netif_dhcpc_stop(s_netif);
            if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
                ESP_LOGW(TAG, "dhcpc stop: %s", esp_err_to_name(err));
            }
            err = esp_netif_dhcpc_start(s_netif);
            if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) {
                ESP_LOGW(TAG, "dhcpc start: %s", esp_err_to_name(err));
            } else {
                ESP_LOGI(TAG, "DHCP start after link-up");
            }
        }
        break;
    case ETHERNET_EVENT_DISCONNECTED:
        s_link_up = false;
        clear_ip();
        snprintf(s_speed, sizeof(s_speed), "down");
        ESP_LOGI(TAG, "link down");
        break;
    case ETHERNET_EVENT_START:
        ESP_LOGI(TAG, "started");
        if (s_netif) {
            esp_err_t err = esp_netif_dhcpc_stop(s_netif);
            if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
                ESP_LOGW(TAG, "dhcpc stop on start: %s", esp_err_to_name(err));
            }
        }
        break;
    case ETHERNET_EVENT_STOP:
        s_link_up = false;
        clear_ip();
        ESP_LOGI(TAG, "stopped");
        break;
    default:
        break;
    }
}

static void got_ip_event_handler(void *arg, esp_event_base_t event_base,
                                 int32_t event_id, void *event_data)
{
    (void)arg;
    (void)event_base;
    (void)event_id;
    ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
    publish_ip(&event->ip_info);
}

static void lost_ip_event_handler(void *arg, esp_event_base_t event_base,
                                  int32_t event_id, void *event_data)
{
    (void)arg;
    (void)event_base;
    (void)event_id;
    (void)event_data;
    clear_ip();
    ESP_LOGW(TAG, "lost IP");
}

static void dhcp_watch_task(void *arg)
{
    (void)arg;
    int wait_s = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        poll_ip();
        if (!s_link_up || s_got_ip || s_netif == NULL) {
            wait_s = 0;
            continue;
        }
        wait_s += 1;
        if ((wait_s % 10) == 0) {
            ESP_LOGI(TAG, "DHCP waiting %ds  ip=%s  rx=%lu tx=%lu dhcp_rx=%lu",
                     wait_s, s_ip, (unsigned long)s_rx_frames,
                     (unsigned long)s_tx_frames, (unsigned long)s_rx_dhcp);
        }
    }
}

esp_err_t net_eth_init(void)
{
    eth_release_txd1();

    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.phy_addr = BOARD_ETH_PHY_ADDR;
    phy_config.reset_gpio_num = BOARD_ETH_PHY_RST_GPIO;
    phy_config.reset_timeout_ms = 1000;
    phy_config.autonego_timeout_ms = 8000;
    phy_config.hw_reset_assert_time_us = 20000;
    phy_config.post_hw_reset_delay_ms = 100;

    eth_esp32_emac_config_t emac_config = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    emac_config.interface = EMAC_DATA_INTERFACE_RMII;
    emac_config.smi_gpio.mdc_num = BOARD_ETH_MDC_GPIO;
    emac_config.smi_gpio.mdio_num = BOARD_ETH_MDIO_GPIO;
    emac_config.clock_config.rmii.clock_mode = EMAC_CLK_EXT_IN;
    emac_config.clock_config.rmii.clock_gpio = BOARD_ETH_RMII_CLK_GPIO;
    emac_config.emac_dataif_gpio.rmii.tx_en_num = BOARD_ETH_TX_EN_GPIO;
    emac_config.emac_dataif_gpio.rmii.txd0_num = BOARD_ETH_TXD0_GPIO;
    emac_config.emac_dataif_gpio.rmii.txd1_num = BOARD_ETH_TXD1_GPIO;
    emac_config.emac_dataif_gpio.rmii.crs_dv_num = BOARD_ETH_CRS_DV_GPIO;
    emac_config.emac_dataif_gpio.rmii.rxd0_num = BOARD_ETH_RXD0_GPIO;
    emac_config.emac_dataif_gpio.rmii.rxd1_num = BOARD_ETH_RXD1_GPIO;

    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac_config, &mac_config);
    ESP_RETURN_ON_FALSE(mac, ESP_FAIL, TAG, "create EMAC failed");
    esp_eth_phy_t *phy = esp_eth_phy_new_ip101(&phy_config);
    if (phy == NULL) {
        mac->del(mac);
        ESP_LOGE(TAG, "create IP101 PHY failed");
        return ESP_FAIL;
    }

    esp_eth_config_t config = ETH_DEFAULT_CONFIG(mac, phy);
    esp_err_t err = esp_eth_driver_install(&config, &s_eth);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "eth driver install failed: %s", esp_err_to_name(err));
        mac->del(mac);
        phy->del(phy);
        return err;
    }

    uint8_t mac_addr[6];
    if (esp_read_mac(mac_addr, ESP_MAC_ETH) == ESP_OK) {
        ESP_RETURN_ON_ERROR(esp_eth_ioctl(s_eth, ETH_CMD_S_MAC_ADDR, mac_addr),
                            TAG, "set ETH MAC failed");
    }

    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    s_netif = esp_netif_new(&netif_cfg);
    ESP_RETURN_ON_FALSE(s_netif, ESP_FAIL, TAG, "eth netif failed");
    /* Prefer wired networking while it has an address, but leave default
     * route selection automatic so Wi-Fi takes over immediately if Ethernet
     * drops. esp_netif_set_default_netif() would pin a dead route forever. */
    esp_netif_set_route_prio(s_netif, 120);
    ESP_RETURN_ON_ERROR(esp_netif_attach(s_netif, esp_eth_new_netif_glue(s_eth)),
                        TAG, "eth netif attach failed");
    esp_netif_set_hostname(s_netif, "esp32p4");

    esp_netif_driver_ifconfig_t drv = {
        .handle = s_eth,
        .transmit = eth_tx_count,
        .driver_free_rx_buffer = eth_free_rx,
        .driver_set_mac_filter = eth_mac_filter,
    };
    ESP_RETURN_ON_ERROR(esp_netif_set_driver_config(s_netif, &drv),
                        TAG, "eth driver config failed");
    ESP_RETURN_ON_ERROR(esp_eth_update_input_path_info(s_eth, eth_rx_count, s_netif),
                        TAG, "rx hook failed");

    ESP_RETURN_ON_ERROR(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID,
                                                   &eth_event_handler, NULL),
                        TAG, "ETH_EVENT register failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP,
                                                   &got_ip_event_handler, NULL),
                        TAG, "IP_EVENT GOT_IP register failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_LOST_IP,
                                                   &lost_ip_event_handler, NULL),
                        TAG, "IP_EVENT LOST_IP register failed");

    ESP_RETURN_ON_ERROR(esp_eth_start(s_eth), TAG, "eth start failed");
    eth_open_rx(s_eth);
    eth_release_txd1();

    uint32_t phy_addr = 0;
    if (esp_eth_ioctl(s_eth, ETH_CMD_G_PHY_ADDR, &phy_addr) == ESP_OK) {
        ESP_LOGI(TAG, "PHY addr=%lu", (unsigned long)phy_addr);
    }

    xTaskCreate(dhcp_watch_task, "eth_dhcp", 3072, NULL, 5, NULL);
    ESP_LOGI(TAG,
             "IP101GRI RMII  MDC=%d MDIO=%d RST=%d CLK_IN=%d TXEN=%d TXD=%d/%d CRS_DV=%d RXD=%d/%d",
             BOARD_ETH_MDC_GPIO, BOARD_ETH_MDIO_GPIO, BOARD_ETH_PHY_RST_GPIO,
             BOARD_ETH_RMII_CLK_GPIO, BOARD_ETH_TX_EN_GPIO,
             BOARD_ETH_TXD0_GPIO, BOARD_ETH_TXD1_GPIO, BOARD_ETH_CRS_DV_GPIO,
             BOARD_ETH_RXD0_GPIO, BOARD_ETH_RXD1_GPIO);
    return ESP_OK;
}

bool net_eth_link_up(void)
{
    return s_link_up;
}

bool net_eth_got_ip(void)
{
    return s_got_ip;
}

void net_eth_get_ip(char *buf, size_t len)
{
    snprintf(buf, len, "%s", s_ip);
}

void net_eth_get_mask(char *buf, size_t len)
{
    snprintf(buf, len, "%s", s_mask);
}

void net_eth_get_gw(char *buf, size_t len)
{
    snprintf(buf, len, "%s", s_gw);
}

void net_eth_get_dns(char *buf, size_t len)
{
    snprintf(buf, len, "%s", s_dns);
}

void net_eth_get_mac(char *buf, size_t len)
{
    snprintf(buf, len, "%s", s_mac);
}

void net_eth_get_speed(char *buf, size_t len)
{
    snprintf(buf, len, "%s", s_speed);
}

uint32_t net_eth_rx_frames(void)
{
    return s_rx_frames;
}

uint32_t net_eth_tx_frames(void)
{
    return s_tx_frames;
}

void net_eth_get_summary(char *buf, size_t len)
{
    if (!s_link_up) {
        snprintf(buf, len, "Ethernet down");
    } else if (!s_got_ip) {
        snprintf(buf, len, "Link up, DHCP...");
    } else {
        snprintf(buf, len, "%s", s_ip);
    }
}
