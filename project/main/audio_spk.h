#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t audio_spk_play(void);
void audio_spk_status(char *buf, size_t len);

#ifdef __cplusplus
}
#endif
