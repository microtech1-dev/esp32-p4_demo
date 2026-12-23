/*
 * Speaker playback. The NS4150B on GPIO53 is enabled only while this plays.
 */

#include "audio_spk.h"

#include <stdio.h>

#include "audio_codec.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "audio_spk";

static void play_task(void *arg)
{
    (void)arg;
    esp_err_t err = audio_play_sample(true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "speaker: %s", esp_err_to_name(err));
    }
    vTaskDelete(NULL);
}

esp_err_t audio_spk_play(void)
{
    if (!audio_codec_ready()) {
        return ESP_ERR_INVALID_STATE; 
    }
    if (audio_codec_busy()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xTaskCreate(play_task, "spk", 8192, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void audio_spk_status(char *buf, size_t len)
{
    audio_codec_status(buf, len);
}
