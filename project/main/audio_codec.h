#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_RATE_HZ   16000

esp_err_t audio_codec_init(void);
bool audio_codec_ready(void);
bool audio_codec_busy(void);
bool audio_hp_inserted(void);
void audio_codec_status(char *buf, size_t len);

/* speaker=true enables the NS4150B amplifier. Headphone leaves it off. */
esp_err_t audio_play_tone(int freq_hz, int duration_ms, bool speaker);
/* 16-bit PCM WAV. speaker=true turns the NS4150B on for the file. */
esp_err_t audio_play_wav(const char *path, bool speaker);
/* Built-in sample-3s.wav (44.1 kHz stereo, resampled to 16 kHz). */
esp_err_t audio_play_sample(bool speaker);
const uint8_t *audio_sample_bytes(size_t *len);
esp_err_t audio_record_pcm(int16_t *stereo, size_t samples, int duration_ms);

#ifdef __cplusplus
}
#endif
