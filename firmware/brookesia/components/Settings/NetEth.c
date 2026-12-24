/*
 * Onboard IP101GRI, RMII. Pin map and bring-up follow project/main/net_eth.c.
 * GPIO35 is TXD1 only. Do not gpio_reset_pin on it: that enables a pull-up
 * and holds RMII TXD1 high so the switch drops every TX frame.
 */
#include "NetEth.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_check.h"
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
#include "esp_rom_gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "NetEth";

#define ETH_MDC_GPIO      GPIO_NUM_31
#define ETH_MDIO_GPIO     GPIO_NUM_52
#define ETH_PHY_RST_GPIO  GPIO_NUM_51
#define ETH_PHY_ADDR      1
#define ETH_RMII_CLK_GPIO GPIO_NUM_50
#define ETH_TX_EN_GPIO    GPIO_NUM_49
#define ETH_TXD0_GPIO     GPIO_NUM_34
#define ETH_TXD1_GPIO     GPIO_NUM_35
#define ETH_CRS_DV_GPIO   GPIO_NUM_28
#define ETH_RXD0_GPIO     GPIO_NUM_29
#define ETH_RXD1_GPIO     GPIO_NUM_30

static esp_eth_handle_t s_eth;
static esp_netif_t *s_netif;
static atomic_bool s_link_up;
static atomic_bool s_got_ip;
static char s_ip[16] = "0.0.0.0";
static char s_mask[16] = "0.0.0.0";
static char s_gw[16] = "0.0.0.0";
static char s_mac[18] = "--:--:--:--:--:--";
static char s_speed[16] = " ";
static char s_dns[16] = "0.0.0.0";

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
    s_got_ip = true;
    ESP_LOGI(TAG, "inet addr=%s mask=%s gw=%s dns=%s mac=%s", s_ip, s_mask, s_gw, s_dns, s_mac);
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

static void eth_release_txd1(void)
{
    gpio_num_t pin = ETH_TXD1_GPIO;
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
            /* Glue already started DHCP on START, before the cable was up. */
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
            ESP_LOGI(TAG, "DHCP waiting %ds  ip=%s", wait_s, s_ip);
        }
    }
}

esp_err_t net_eth_init(void)
{
    if (s_eth) {
        return ESP_OK;
    }
    eth_release_txd1();

    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.phy_addr = ETH_PHY_ADDR;
    phy_config.reset_gpio_num = ETH_PHY_RST_GPIO;
    phy_config.reset_timeout_ms = 1000;
    phy_config.autonego_timeout_ms = 8000;
    phy_config.hw_reset_assert_time_us = 20000;
    phy_config.post_hw_reset_delay_ms = 100;

    eth_esp32_emac_config_t emac_config = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    emac_config.interface = EMAC_DATA_INTERFACE_RMII;
    emac_config.smi_gpio.mdc_num = ETH_MDC_GPIO;
    emac_config.smi_gpio.mdio_num = ETH_MDIO_GPIO;
    emac_config.clock_config.rmii.clock_mode = EMAC_CLK_EXT_IN;
    emac_config.clock_config.rmii.clock_gpio = ETH_RMII_CLK_GPIO;
    emac_config.emac_dataif_gpio.rmii.tx_en_num = ETH_TX_EN_GPIO;
    emac_config.emac_dataif_gpio.rmii.txd0_num = ETH_TXD0_GPIO;
    emac_config.emac_dataif_gpio.rmii.txd1_num = ETH_TXD1_GPIO;
    emac_config.emac_dataif_gpio.rmii.crs_dv_num = ETH_CRS_DV_GPIO;
    emac_config.emac_dataif_gpio.rmii.rxd0_num = ETH_RXD0_GPIO;
    emac_config.emac_dataif_gpio.rmii.rxd1_num = ETH_RXD1_GPIO;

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
    /* Prefer wired networking while it has an address. Leave default-route
     * selection automatic so Wi-Fi takes over if Ethernet drops. */
    esp_netif_set_route_prio(s_netif, 120);
    ESP_RETURN_ON_ERROR(esp_netif_attach(s_netif, esp_eth_new_netif_glue(s_eth)),
                        TAG, "eth netif attach failed");
    esp_netif_set_hostname(s_netif, "esp32p4");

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

    xTaskCreate(dhcp_watch_task, "eth_dhcp", 3072, NULL, 5, NULL);
    ESP_LOGI(TAG, "IP101GRI RMII started");
    return ESP_OK;
}

bool net_eth_link_up(void)
{
    return s_link_up;
}

bool net_eth_got_ip(void)
{
    return s_link_up && s_got_ip;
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
