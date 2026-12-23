#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_MIC_PATH  "/firmware/record.wav"

esp_err_t audio_mic_init(void);
esp_err_t audio_mic_record(void);
void audio_mic_status(char *buf, size_t len);
const char *audio_mic_path(void);

#ifdef __cplusplus
}
#endif
