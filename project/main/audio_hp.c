/*
 * Headphone playback. Codec analog feeds the jack and the NS4150B.
 * GPIO53 follows the jack switch: plug = high (jack+speaker), unplug = low.
 */

#include "audio_hp.h"

#include "audio_codec.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "audio_hp";

static void play_task(void *arg)
{
    (void)arg;
    esp_err_t err = audio_play_sample(false);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "headphone: %s", esp_err_to_name(err));
    }
    vTaskDelete(NULL);
}

esp_err_t audio_hp_play(void)
{
    if (!audio_codec_ready() || audio_codec_busy()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xTaskCreate(play_task, "hp", 8192, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void audio_hp_status(char *buf, size_t len)
{
    audio_codec_status(buf, len);
}
