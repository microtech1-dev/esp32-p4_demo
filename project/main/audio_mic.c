/*
 * Record the ES8311 microphone and store a WAV under the firmware
 * filesystem (/firmware/record.wav on the "storage" FAT partition).
 */

#include "audio_mic.h"

#include <stdio.h>
#include <string.h>

#include "audio_codec.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wear_levelling.h"

static const char *TAG = "audio_mic";

#define REC_MS      3000
#define REC_FRAMES  (AUDIO_RATE_HZ * REC_MS / 1000)

static wl_handle_t s_wl = WL_INVALID_HANDLE;
static bool s_mounted;
static char s_saved[64] = "not recorded";

static void write_wav(FILE *f, const int16_t *pcm, uint32_t frames)
{
    uint32_t data_bytes = frames * 4;
    uint32_t riff = 36 + data_bytes;
    uint16_t ch = 2;
    uint16_t bits = 16;
    uint32_t rate = AUDIO_RATE_HZ;
    uint32_t byte_rate = rate * ch * bits / 8;
    uint16_t block = ch * bits / 8;
    fwrite("RIFF", 1, 4, f);
    fwrite(&riff, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f);
    uint32_t fmt_size = 16;
    uint16_t audio_fmt = 1;
    fwrite(&fmt_size, 4, 1, f);
    fwrite(&audio_fmt, 2, 1, f);
    fwrite(&ch, 2, 1, f);
    fwrite(&rate, 4, 1, f);
    fwrite(&byte_rate, 4, 1, f);
    fwrite(&block, 2, 1, f);
    fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f);
    fwrite(&data_bytes, 4, 1, f);
    fwrite(pcm, 1, data_bytes, f);
}

esp_err_t audio_mic_init(void)
{
    const esp_vfs_fat_mount_config_t cfg = {
        .format_if_mount_failed = true,
        .max_files = 4,
        .allocation_unit_size = 4096,
    };
    esp_err_t err = esp_vfs_fat_spiflash_mount_rw_wl("/firmware", "storage", &cfg, &s_wl);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "mount /firmware failed: %s (reflash the partition table)",
                 esp_err_to_name(err));
        snprintf(s_saved, sizeof(s_saved), "no /firmware");
        return err;
    }
    s_mounted = true;
    ESP_LOGI(TAG, "firmware files mounted at /firmware");
    size_t sample_len = 0;
    const uint8_t *sample = audio_sample_bytes(&sample_len);
    bool have = false;
    FILE *existing = fopen("/firmware/sample-3s.wav", "rb");
    if (existing) {
        fseek(existing, 0, SEEK_END);
        have = ftell(existing) == (long)sample_len;
        fclose(existing);
    }
    if (!have && sample && sample_len) {
        FILE *out = fopen("/firmware/sample-3s.wav", "wb");
        if (out) {
            size_t wr = fwrite(sample, 1, sample_len, out);
            fclose(out);
            ESP_LOGI(TAG, "preset /firmware/sample-3s.wav  %u bytes", (unsigned)wr);
        } else {
            ESP_LOGW(TAG, "could not write /firmware/sample-3s.wav");
        }
    }
    snprintf(s_saved, sizeof(s_saved), "ready  %s", AUDIO_MIC_PATH);
    return ESP_OK;
}

static void rec_task(void *arg)
{
    (void)arg;
    const char *path = s_mounted ? AUDIO_MIC_PATH : "/sdcard/record.wav";
    int16_t *pcm = heap_caps_malloc(REC_FRAMES * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (pcm == NULL) {
        snprintf(s_saved, sizeof(s_saved), "no memory");
        vTaskDelete(NULL);
        return;
    }
    esp_err_t err = audio_record_pcm(pcm, REC_FRAMES, REC_MS);
    if (err == ESP_OK) {
        FILE *f = fopen(path, "wb");
        if (f == NULL && s_mounted) {
            path = "/sdcard/record.wav";
            f = fopen(path, "wb");
        }
        if (f == NULL) {
            snprintf(s_saved, sizeof(s_saved), "cannot write");
            ESP_LOGW(TAG, "open record file failed");
        } else {
            write_wav(f, pcm, REC_FRAMES);
            fclose(f);
            snprintf(s_saved, sizeof(s_saved), "playing");
            ESP_LOGI(TAG, "saved %s  %d ms, playback", path, REC_MS);
            heap_caps_free(pcm);
            pcm = NULL;
            err = audio_play_wav(path, false);
            if (err == ESP_OK) {
                snprintf(s_saved, sizeof(s_saved), "saved %s", path);
            } else {
                snprintf(s_saved, sizeof(s_saved), "saved, play %s", esp_err_to_name(err));
            }
        }
    } else {
        snprintf(s_saved, sizeof(s_saved), "record %s", esp_err_to_name(err));
    }
    heap_caps_free(pcm);
    vTaskDelete(NULL);
}

esp_err_t audio_mic_record(void)
{
    if (!audio_codec_ready() || audio_codec_busy()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xTaskCreate(rec_task, "mic", 8192, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void audio_mic_status(char *buf, size_t len)
{
    if (audio_codec_busy()) {
        audio_codec_status(buf, len);
        return;
    }
    snprintf(buf, len, "%s", s_saved);
}

const char *audio_mic_path(void)
{
    return AUDIO_MIC_PATH;
}
