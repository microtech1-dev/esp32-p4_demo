/*
 * Schematic path:
 *   MIC-3729 analog out -> ES8311 MIC1P/MIC1N -> ADC -> I2S_ASDOUT (GPIO11)
 *   I2S_DSDIN (GPIO9) -> ES8311 DAC -> OUTP/OUTN
 *   OUTP/OUTN -> headphone jack and NS4150B in parallel
 * Jack switch on PA_CTRL: unplugged grounds GPIO53 (amp off), plugged
 * lets GPIO53 go high (amp on) so the jack and the speaker play together.
 * Codec CE is pulled up on the board. The mic is analog, so the ES8311
 * digital-mic bit stays off.
 */

#include "audio_codec.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "board_pins.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_private/esp_gpio_reserve.h"
#include "tp_gt911.h"

static const char *TAG = "audio";

#define ES8311_ADDR  BOARD_I2C_ADDR_ES8311

static i2c_master_dev_handle_t s_es;
static i2s_chan_handle_t s_tx;
static i2s_chan_handle_t s_rx;
static SemaphoreHandle_t s_lock;
static bool s_ready;
static bool s_busy;
static volatile bool s_hp_in;
static char s_status[64] = "idle";

static void set_status(const char *text)
{
    snprintf(s_status, sizeof(s_status), "%s", text);
}

static esp_err_t es_wr(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_es, buf, sizeof(buf), 100);
}

static esp_err_t es8311_bringup(void)
{
    /* Slave, MCLK from the pad, 16 kHz, 16-bit Philips I2S, DAC+ADC on. */
    static const uint8_t seq[][2] = {
        {0x0D, 0xFA}, {0x44, 0x08}, {0x44, 0x08},
        {0x01, 0x30}, {0x02, 0x00}, {0x03, 0x10}, {0x16, 0x24},
        {0x04, 0x10}, {0x05, 0x00}, {0x0B, 0x00}, {0x0C, 0x00},
        {0x10, 0x1F}, {0x11, 0x7F}, {0x00, 0x80}, {0x01, 0x3F},
        {0x06, 0x03}, {0x13, 0x10}, {0x1B, 0x0A}, {0x1C, 0x6A},
        {0x44, 0x58},
        {0x02, 0x00}, {0x05, 0x00}, {0x03, 0x10}, {0x04, 0x20},
        {0x07, 0x00}, {0x08, 0xFF}, {0x06, 0x03},
        {0x09, 0x0C}, {0x0A, 0x0C},
        {0x00, 0x80}, {0x01, 0x3F}, {0x09, 0x0C}, {0x0A, 0x0C},
        {0x17, 0xBF}, {0x0E, 0x02}, {0x12, 0x00}, {0x14, 0x1A},
        {0x0D, 0x01}, {0x15, 0x40}, {0x37, 0x08}, {0x45, 0x00},
        {0x32, 0xCC}, {0x31, 0x00},
        /* Analog MIC-3729 into the PGA. 0x04 is +24 dB. Bit 6 of 0x14 stays
         * clear so the digital-mic input is not selected. */
        {0x16, 0x04}, {0x14, 0x1A},
    };
    esp_err_t err = ESP_OK;
    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
        err = es_wr(seq[i][0], seq[i][1]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "ES8311 reg 0x%02X: %s", seq[i][0], esp_err_to_name(err));
            return err;
        }
    }
    return ESP_OK;
}

static void pa_set(bool on)
{
    gpio_set_direction(BOARD_PA_CTRL_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(BOARD_PA_CTRL_GPIO, on ? 1 : 0);
}

/* Empty jack shorts PA_CTRL to ground (reads 0). Plug opens the switch
 * (pull-up reads 1). Drive GPIO53 to that level: in=high, out=low. */
static bool sense_hp(void)
{
    gpio_set_direction(BOARD_PA_CTRL_GPIO, GPIO_MODE_INPUT);
    gpio_pullup_en(BOARD_PA_CTRL_GPIO);
    vTaskDelay(pdMS_TO_TICKS(2));
    int lvl = gpio_get_level(BOARD_PA_CTRL_GPIO);
    gpio_pullup_dis(BOARD_PA_CTRL_GPIO);
    return lvl != 0;
}

static void apply_pa(void)
{
    pa_set(s_hp_in);
}

static void hp_det_task(void *arg)
{
    (void)arg;
    while (true) {
        bool hp = sense_hp();
        if (hp != s_hp_in) {
            s_hp_in = hp;
            ESP_LOGI(TAG, "headphone %s  GPIO%d=%d",
                     hp ? "in (speaker+jack)" : "out",
                     BOARD_PA_CTRL_GPIO, hp ? 1 : 0);
        }
        apply_pa();
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

static void route_output(bool speaker)
{
    (void)speaker;
    s_hp_in = sense_hp();
    apply_pa();
    /* 0x31 bit5/6 mute the DAC. 0x32 = 0xCC is 80% of full scale. */
    es_wr(0x31, 0x00);
    es_wr(0x32, 0xCC);
    ESP_LOGI(TAG, "play  hp=%s  PA GPIO%d=%d  dac=80%%  (plug: jack+speaker together)",
             s_hp_in ? "in" : "out",
             BOARD_PA_CTRL_GPIO, gpio_get_level(BOARD_PA_CTRL_GPIO));
    vTaskDelay(pdMS_TO_TICKS(80));
}

static void route_idle(void)
{
    es_wr(0x31, 0x60);
    apply_pa();
}

esp_err_t audio_codec_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }
    i2c_master_bus_handle_t bus = tp_gt911_get_bus();
    if (bus == NULL) {
        set_status("I2C bus missing");
        return ESP_ERR_INVALID_STATE;
    }
    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    gpio_config_t pa = {
        .pin_bit_mask = 1ULL << BOARD_PA_CTRL_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    /* Boot already claimed GPIO53 to hold the amplifier off. */
    esp_gpio_revoke(1ULL << BOARD_PA_CTRL_GPIO);
    ESP_RETURN_ON_ERROR(gpio_config(&pa), TAG, "PA gpio");
    gpio_set_drive_capability(BOARD_PA_CTRL_GPIO, GPIO_DRIVE_CAP_3);
    pa_set(false);

    const i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = ES8311_ADDR,
        .scl_speed_hz = BOARD_I2C_FREQ_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &dev, &s_es), TAG, "ES8311 add");
    ESP_RETURN_ON_ERROR(es8311_bringup(), TAG, "ES8311 init");

    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.auto_clear = true;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan, &s_tx, &s_rx), TAG, "i2s channel");
    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_RATE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = BOARD_I2S_MCLK_GPIO,
            .bclk = BOARD_I2S_BCK_GPIO,
            .ws = BOARD_I2S_WS_GPIO,
            .dout = BOARD_I2S_DOUT_GPIO,
            .din = BOARD_I2S_DIN_GPIO,
        },
    };
    std.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx, &std), TAG, "i2s tx");
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_rx, &std), TAG, "i2s rx");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx), TAG, "i2s tx en");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_rx), TAG, "i2s rx en");

    s_ready = true;
    set_status("ES8311 ready");
    if (xTaskCreatePinnedToCore(hp_det_task, "hp_det", 3072, NULL, 2, NULL, 0) != pdPASS) {
        ESP_LOGW(TAG, "headphone detect task not started");
    }
    ESP_LOGI(TAG, "ES8311  MIC-3729 analog  NS4150B CTRL=GPIO%d (plug=high, unplug=low)",
             BOARD_PA_CTRL_GPIO);
    ESP_LOGI(TAG, "I2S MCLK=%d SCLK=%d LRCK=%d DSDIN=%d ASDOUT=%d",
             BOARD_I2S_MCLK_GPIO, BOARD_I2S_BCK_GPIO, BOARD_I2S_WS_GPIO,
             BOARD_I2S_DOUT_GPIO, BOARD_I2S_DIN_GPIO);
    return ESP_OK;
}

bool audio_codec_ready(void)
{
    return s_ready;
}

bool audio_codec_busy(void)
{
    return s_busy;
}

bool audio_hp_inserted(void)
{
    return s_hp_in;
}

void audio_codec_status(char *buf, size_t len)
{
    snprintf(buf, len, "%s", s_status);
}

esp_err_t audio_play_tone(int freq_hz, int duration_ms, bool speaker)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    s_busy = true;
    set_status(speaker ? "speaker playing" : "headphone playing");
    route_output(speaker);

    const int chunk = 256;
    int16_t buf[chunk * 2];
    float phase = 0.0f;
    const float step = 2.0f * 3.14159265f * (float)freq_hz / (float)AUDIO_RATE_HZ;
    int left = AUDIO_RATE_HZ * duration_ms / 1000;
    esp_err_t err = ESP_OK;
    while (left > 0 && err == ESP_OK) {
        int n = left > chunk ? chunk : left;
        for (int i = 0; i < n; i++) {
            int16_t s = (int16_t)(sinf(phase) * 8000.0f);
            phase += step;
            if (phase > 2.0f * 3.14159265f) {
                phase -= 2.0f * 3.14159265f;
            }
            buf[i * 2] = s;
            buf[i * 2 + 1] = s;
        }
        size_t wrote = 0;
        err = i2s_channel_write(s_tx, buf, (size_t)n * 4, &wrote, pdMS_TO_TICKS(1000));
        left -= n;
    }
    route_idle();
    s_busy = false;
    set_status(err == ESP_OK ? "play done" : "play failed");
    xSemaphoreGive(s_lock);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "%s %d Hz %d ms", speaker ? "speaker" : "headphone", freq_hz, duration_ms);
    }
    return err;
}

extern const uint8_t sample_3s_wav_start[] asm("_binary_sample_3s_wav_start");
extern const uint8_t sample_3s_wav_end[] asm("_binary_sample_3s_wav_end");

static bool wav_data(FILE *f, uint32_t *rate, uint16_t *channels, uint32_t *data_bytes)
{
    char id[4];
    uint32_t size = 0;
    if (fread(id, 1, 4, f) != 4 || memcmp(id, "RIFF", 4) != 0) {
        return false;
    }
    if (fread(&size, 4, 1, f) != 1) {
        return false;
    }
    if (fread(id, 1, 4, f) != 4 || memcmp(id, "WAVE", 4) != 0) {
        return false;
    }
    bool have_fmt = false;
    while (fread(id, 1, 4, f) == 4) {
        if (fread(&size, 4, 1, f) != 1) {
            return false;
        }
        if (memcmp(id, "fmt ", 4) == 0) {
            uint16_t fmt = 0;
            uint16_t ch = 0;
            uint32_t sample_rate = 0;
            uint32_t byte_rate = 0;
            uint16_t block = 0;
            uint16_t bits = 0;
            if (fread(&fmt, 2, 1, f) != 1 || fread(&ch, 2, 1, f) != 1 ||
                fread(&sample_rate, 4, 1, f) != 1 || fread(&byte_rate, 4, 1, f) != 1 ||
                fread(&block, 2, 1, f) != 1 || fread(&bits, 2, 1, f) != 1) {
                return false;
            }
            if (size > 16 && fseek(f, (long)(size - 16), SEEK_CUR) != 0) {
                return false;
            }
            if (fmt != 1 || bits != 16 || (ch != 1 && ch != 2) || sample_rate < 8000) {
                return false;
            }
            *rate = sample_rate;
            *channels = ch;
            have_fmt = true;
        } else if (memcmp(id, "data", 4) == 0) {
            *data_bytes = size;
            return have_fmt;
        } else if (fseek(f, (long)(size + (size & 1)), SEEK_CUR) != 0) {
            return false;
        }
    }
    return false;
}

static bool read_frame(FILE *f, uint16_t channels, uint32_t *left, int16_t *l, int16_t *r)
{
    if (*left < (uint32_t)channels * 2) {
        return false;
    }
    int16_t s[2] = {0, 0};
    if (fread(s, 2, channels, f) != channels) {
        return false;
    }
    *left -= (uint32_t)channels * 2;
    *l = s[0];
    *r = (channels == 2) ? s[1] : s[0];
    return true;
}

static esp_err_t play_wav_file(FILE *f, const char *name, bool speaker)
{
    uint32_t rate = 0;
    uint16_t channels = 0;
    uint32_t data_bytes = 0;
    if (!wav_data(f, &rate, &channels, &data_bytes)) {
        set_status("bad wav");
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    s_busy = true;
    set_status(speaker ? "speaker playing" : "headphone playing");
    route_output(speaker);

    /* Codec stays at 16 kHz. Other rates are linearly resampled. */
    const int32_t step = (int32_t)(((int64_t)rate << 16) / AUDIO_RATE_HZ);
    int32_t phase = 0;
    int16_t prev_l = 0;
    int16_t prev_r = 0;
    int16_t cur_l = 0;
    int16_t cur_r = 0;
    bool more = read_frame(f, channels, &data_bytes, &cur_l, &cur_r);
    prev_l = cur_l;
    prev_r = cur_r;
    esp_err_t err = ESP_OK;
    int16_t outbuf[256 * 2];
    while (more && err == ESP_OK) {
        int n = 0;
        for (; n < 256; n++) {
            int32_t frac = phase & 0xffff;
            int32_t l = prev_l + (((int32_t)cur_l - prev_l) * frac >> 16);
            int32_t r = prev_r + (((int32_t)cur_r - prev_r) * frac >> 16);
            outbuf[n * 2] = (int16_t)l;
            outbuf[n * 2 + 1] = (int16_t)r;
            phase += step;
            while (phase >= 0x10000) {
                phase -= 0x10000;
                prev_l = cur_l;
                prev_r = cur_r;
                if (!read_frame(f, channels, &data_bytes, &cur_l, &cur_r)) {
                    more = false;
                    n++;
                    goto write_chunk;
                }
            }
        }
write_chunk:
        if (n > 0) {
            size_t wrote = 0;
            err = i2s_channel_write(s_tx, outbuf, (size_t)n * 4, &wrote, pdMS_TO_TICKS(1000));
        }
        if (!more) {
            break;
        }
    }
    route_idle();
    s_busy = false;
    set_status(err == ESP_OK ? "play done" : "play failed");
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "%s %s  %lu Hz -> %d Hz", speaker ? "speaker" : "headphone",
             name, (unsigned long)rate, AUDIO_RATE_HZ);
    return err;
}

esp_err_t audio_play_wav(const char *path, bool speaker)
{
    if (!s_ready || path == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        set_status("missing wav");
        ESP_LOGW(TAG, "open %s failed", path);
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = play_wav_file(f, path, speaker);
    fclose(f);
    return err;
}

const uint8_t *audio_sample_bytes(size_t *len)
{
    size_t n = (size_t)(sample_3s_wav_end - sample_3s_wav_start);
    if (len) {
        *len = n;
    }
    return sample_3s_wav_start;
}

esp_err_t audio_play_sample(bool speaker)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    size_t n = 0;
    const uint8_t *bytes = audio_sample_bytes(&n);
    FILE *f = fmemopen((void *)bytes, n, "r");
    if (f == NULL) {
        set_status("sample open failed");
        return ESP_FAIL;
    }
    esp_err_t err = play_wav_file(f, "sample-3s.wav", speaker);
    fclose(f);
    return err;
}

esp_err_t audio_record_pcm(int16_t *stereo, size_t samples, int duration_ms)
{
    if (!s_ready || stereo == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    s_busy = true;
    route_idle();
    set_status("recording");
    size_t got = 0;
    esp_err_t err = i2s_channel_read(s_rx, stereo, samples * 2 * sizeof(int16_t),
                                     &got, pdMS_TO_TICKS(duration_ms + 2000));
    s_busy = false;
    set_status(err == ESP_OK ? "record done" : "record failed");
    xSemaphoreGive(s_lock);
    return err;
}
