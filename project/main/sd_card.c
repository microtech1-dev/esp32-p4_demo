/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * microSD on SDMMC slot 0 IOMUX (CLK43 CMD44 D0-D3 39-42).
 * Slot 1 is the ESP32-C6. On mount failure only slot 0 is dropped so the
 * Hosted controller stays up. LDO channel 4 feeds the SD IO rail.
 */

#include "sd_card.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board_pins.h"
#include "driver/gpio.h"
#include "net_wifi.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"
#include "vfs_fat_internal.h"

static const char *TAG = "sd_card";

#define SD_MOUNT    "/sdcard"
#define SD_LDO_CHAN 4

static SemaphoreHandle_t s_mux;
static sd_card_info_t s_info;
static sdmmc_card_t *s_card;
static sd_pwr_ctrl_handle_t s_pwr;
static bool s_slot0;

static void fill_listing(char *buf, size_t len)
{
    buf[0] = 0;
    DIR *dir = opendir(SD_MOUNT);
    if (dir == NULL) {
        snprintf(buf, len, "(cannot list)");
        return;
    }
    size_t used = 0;
    int n = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && n < 6) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        int wr = snprintf(buf + used, len - used, "%s%s", used ? "  " : "", ent->d_name);
        if (wr < 0 || (size_t)wr >= len - used) {
            break;
        }
        used += (size_t)wr;
        n++;
    }
    closedir(dir);
    if (buf[0] == 0) {
        snprintf(buf, len, "(empty)");
    }
}

static esp_err_t sd_power_on(void)
{
    if (s_pwr) {
        return ESP_OK;
    }
    sd_pwr_ctrl_ldo_config_t ldo = {
        .ldo_chan_id = SD_LDO_CHAN,
    };
    esp_err_t err = sd_pwr_ctrl_new_on_chip_ldo(&ldo, &s_pwr);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LDO%d enable failed: %s", SD_LDO_CHAN, esp_err_to_name(err));
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    return ESP_OK;
}

/* CMD and DAT high, CLK undriven. An already-inserted card then powers
 * into SD mode instead of clamping the bus while the panel starts. */
static void sd_bus_idle(void)
{
    const gpio_num_t dat[] = {
        BOARD_SD_CMD_GPIO, BOARD_SD_D0_GPIO, BOARD_SD_D1_GPIO,
        BOARD_SD_D2_GPIO, BOARD_SD_D3_GPIO,
    };
    uint64_t mask = 0;
    for (size_t i = 0; i < sizeof(dat) / sizeof(dat[0]); i++) {
        mask |= 1ULL << dat[i];
    }
    gpio_config_t cfg = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
    gpio_config_t clk = {
        .pin_bit_mask = 1ULL << BOARD_SD_CLK_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&clk);
}

static const char *sd_fail_reason(esp_err_t err)
{
    if (err == ESP_ERR_TIMEOUT) {
        return "no ACMD41 answer (power or D3 low)";
    }
    if (err == ESP_ERR_INVALID_CRC) {
        return "CMD response CRC failed";
    }
    if (err == ESP_ERR_NOT_FOUND) {
        return "no FAT filesystem";
    }
    return esp_err_to_name(err);
}

/* Slot 0 and slot 1 share the SDMMC first-stage divider. Card probe uses
 * 400 kHz and moves that divider, which slows the C6. Put slot 1 back. */
static void restore_c6_clk(void)
{
#if BOARD_ENABLE_WIFI
    if (!net_wifi_ready()) {
        return;
    }
    const int slot = CONFIG_ESP_HOSTED_SDIO_SLOT;
    esp_err_t err = sdmmc_host_set_card_clk(slot, CONFIG_ESP_HOSTED_SDIO_CLOCK_FREQ_KHZ);
    if (err == ESP_OK) {
        err = sdmmc_host_set_cclk_always_on(slot, true);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "restore C6 SDIO clock: %s", esp_err_to_name(err));
    }
#else
    return;
#endif
}

static void drop_slot0(void)
{
    if (!s_slot0) {
        return;
    }
    /* Removes slot 0 only. Slot 1 (C6) stays, so del_controller is a no-op.
     * This also disables the CLK pin, so only use it when giving up the slot. */
    sdmmc_host_deinit_slot(SDMMC_HOST_SLOT_0);
    s_slot0 = false;
}

static esp_err_t mount_sdio(void)
{
    esp_err_t err = ESP_OK;
    if (!s_slot0) {
        err = sdmmc_host_init();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return err;
        }

        sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
        slot.width = 4;
        slot.clk = BOARD_SD_CLK_GPIO;
        slot.cmd = BOARD_SD_CMD_GPIO;
        slot.d0 = BOARD_SD_D0_GPIO;
        slot.d1 = BOARD_SD_D1_GPIO;
        slot.d2 = BOARD_SD_D2_GPIO;
        slot.d3 = BOARD_SD_D3_GPIO;
        slot.d4 = GPIO_NUM_NC;
        slot.d5 = GPIO_NUM_NC;
        slot.d6 = GPIO_NUM_NC;
        slot.d7 = GPIO_NUM_NC;
        slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

        err = sdmmc_host_init_slot(SDMMC_HOST_SLOT_0, &slot);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "slot 0 init: %s", esp_err_to_name(err));
            return err;
        }
        s_slot0 = true;
    }

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.flags &= ~(SDMMC_HOST_FLAG_8BIT | SDMMC_HOST_FLAG_DDR);
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    host.io_voltage = 3.3f;
    host.command_timeout_ms = 2000;
    host.pwr_ctrl_handle = s_pwr;

    sdmmc_card_t *card = calloc(1, sizeof(*card));
    if (card == NULL) {
        drop_slot0();
        return ESP_ERR_NO_MEM;
    }
    err = sdmmc_card_init(&host, card);
    if (err != ESP_OK) {
        free(card);
        return err;
    }

    esp_vfs_fat_mount_config_t mount_cfg = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };
    err = esp_vfs_fat_mount_initialized(card, SD_MOUNT, &mount_cfg);
    if (err != ESP_OK) {
        free(card);
        drop_slot0();
        return err;
    }

    sd_card_info_t info = {0};
    info.mounted = true;
    memcpy(info.name, card->cid.name, 8);
    info.name[8] = 0;
    uint64_t bytes = (uint64_t)card->csd.capacity * (uint64_t)card->csd.sector_size;
    info.size_mb = (uint32_t)(bytes / (1024ULL * 1024ULL));
    if (card->is_mmc) {
        snprintf(info.fs, sizeof(info.fs), "MMC");
    } else if (card->ocr & (1U << 30)) {
        snprintf(info.fs, sizeof(info.fs), "SDHC");
    } else {
        snprintf(info.fs, sizeof(info.fs), "SD");
    }
    s_card = card;
    char listing[sizeof(s_info.listing)];
    fill_listing(listing, sizeof(listing));
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_info = info;
    memcpy(s_info.listing, listing, sizeof(listing));
    s_info.error[0] = 0;
    xSemaphoreGive(s_mux);
    ESP_LOGI(TAG, "SDIO 4-bit mounted %s  slot 0  %s  %u MB  files: %s",
             SD_MOUNT, info.name, (unsigned)info.size_mb, listing);
    sdmmc_card_print_info(stdout, card);
    return ESP_OK;
}

static void note_error(esp_err_t err, int tries)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (!s_info.mounted) {
        snprintf(s_info.error, sizeof(s_info.error), "%s", sd_fail_reason(err));
    }
    xSemaphoreGive(s_mux);
    if (tries <= 2 || (tries % 4) == 0) {
        ESP_LOGW(TAG, "SDIO not mounted: %s", sd_fail_reason(err));
    }
}

static void try_mount(int tries)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    bool already = s_info.mounted;
    xSemaphoreGive(s_mux);
    if (already) {
        return;
    }
    if (net_wifi_hosted_busy()) {
        return;
    }

    esp_err_t err = sd_power_on();
    if (err != ESP_OK) {
        note_error(err, tries);
        return;
    }
    ESP_LOGI(TAG, "SDIO 4-bit slot 0  CLK43 CMD44 D0-D3 39-42  LDO%d", SD_LDO_CHAN);
    err = mount_sdio();
    if (err == ESP_OK) {
        restore_c6_clk();
        return;
    }
    ESP_LOGW(TAG, "SDIO 4-bit failed: %s (%s)",
             esp_err_to_name(err), sd_fail_reason(err));
    note_error(err, tries);
    restore_c6_clk();
}

static void sd_task(void *arg)
{
    (void)arg;
    for (int tries = 1; tries <= 4; tries++) {
        vTaskDelay(pdMS_TO_TICKS(15000));
        try_mount(tries);
        xSemaphoreTake(s_mux, portMAX_DELAY);
        bool mounted = s_info.mounted;
        xSemaphoreGive(s_mux);
        if (mounted) {
            break;
        }
    }
    vTaskDelete(NULL);
}

esp_err_t sd_card_prepare(void)
{
    if (!BOARD_ENABLE_SD) {
        return ESP_OK;
    }
    esp_err_t err = sd_power_on();
    sd_bus_idle();
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "SD bus idle before LCD  LDO%d on  CMD/DAT pull-up", SD_LDO_CHAN);
    }
    return err;
}

esp_err_t sd_card_init(void)
{
    if (s_mux == NULL) {
        s_mux = xSemaphoreCreateMutex();
        if (s_mux == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (!BOARD_ENABLE_SD) {
        snprintf(s_info.error, sizeof(s_info.error), "disabled");
        ESP_LOGI(TAG, "SD card test disabled");
        return ESP_OK;
    }
    snprintf(s_info.error, sizeof(s_info.error), "scanning");
    /* Panel reset already finished and the UI is on screen. Drop the SoC
     * drive on GPIO45 (no internal pull) so the board can power the card.
     * Doing this before MIPI init lets a pre-inserted card drag the reset
     * line and the UI never appears. */
    gpio_set_direction(BOARD_LCD_RST_GPIO, GPIO_MODE_DISABLE);
    gpio_pullup_dis(BOARD_LCD_RST_GPIO);
    gpio_pulldown_dis(BOARD_LCD_RST_GPIO);
    ESP_LOGI(TAG, "GPIO%d released for SD power (after UI)", BOARD_LCD_RST_GPIO);
    vTaskDelay(pdMS_TO_TICKS(200));
    /* Slot 1 (C6) must already own the SDMMC controller. */
    for (int i = 0; i < 80 && net_wifi_hosted_busy(); i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    try_mount(0);
    if (xTaskCreatePinnedToCore(sd_task, "sd_card", 8192, NULL, 2, NULL, 0) != pdPASS) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

void sd_card_get_info(sd_card_info_t *out)
{
    if (out == NULL) {
        return;
    }
    if (s_mux == NULL) {
        memset(out, 0, sizeof(*out));
        snprintf(out->error, sizeof(out->error), "not started");
        return;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    *out = s_info;
    xSemaphoreGive(s_mux);
}
