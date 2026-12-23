#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool mounted;
    uint32_t size_mb;
    char name[24];
    char fs[16];
    char listing[96];
    char error[64];
} sd_card_info_t;

/* Call before the LCD reset pulse. Powers the SD IO rail and idles the
 * bus so a card that is already inserted cannot back-power the chip. */
esp_err_t sd_card_prepare(void);
esp_err_t sd_card_init(void);
void sd_card_get_info(sd_card_info_t *out);

#ifdef __cplusplus
}
#endif
