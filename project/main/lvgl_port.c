/*
 * SPDX-FileCopyrightText: 2026
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * LVGL v9 port on the MIPI-DSI DPI panel (RGB565, direct framebuffer).
 */

#include "lvgl_port.h"

#include <sys/param.h>

#include "esp_cache.h"
#include "esp_check.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_touch.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ili9881c_f070a62.h"

static const char *TAG = "lvgl_port";

#define LVGL_TICK_PERIOD_MS     2
#define LVGL_TASK_STACK_SIZE    (8 * 1024)
#define LVGL_TASK_PRIORITY      6
#define LVGL_TASK_CORE          1
#define LVGL_TASK_MAX_DELAY_MS  500
#define LVGL_TASK_MIN_DELAY_MS  2
#define ALIGN_UP(num, align)    (((num) + ((align) - 1)) & ~((align) - 1))
#define ALIGN_DOWN(num, align)  ((num) & ~((align) - 1))

static SemaphoreHandle_t s_lvgl_mux;
static lv_display_t *s_display;
static uint8_t *s_fb;

static void lvgl_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    (void)disp;
    (void)px_map;
    /* Direct mode draws into the DPI framebuffer. Only write back cache
     * for the dirty rows; partial copies left black horizontal bars. */
    if (s_fb && area->y2 >= area->y1) {
        size_t offset = (size_t)area->y1 * BOARD_LCD_H_RES * sizeof(lv_color16_t);
        size_t bytes = (size_t)(area->y2 - area->y1 + 1) * BOARD_LCD_H_RES * sizeof(lv_color16_t);
        esp_cache_msync(s_fb + offset, bytes,
                        ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    }
    lv_display_flush_ready(disp);
}

static void rounder_flush_area_cb(lv_event_t *event)
{
    lv_area_t *area = lv_event_get_invalidated_area(event);
    area->x1 = 0;
    area->x2 = BOARD_LCD_H_RES - 1;
    area->y1 = ALIGN_DOWN(area->y1, 2);
    area->y2 = ALIGN_UP(area->y2 + 1, 2) - 1;
}

static void increase_lvgl_tick(void *arg)
{
    (void)arg;
    lv_tick_inc(LVGL_TICK_PERIOD_MS);
}

static void lvgl_port_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "LVGL task started");
    while (true) {
        uint32_t time_till_next_ms = LVGL_TASK_MAX_DELAY_MS;
        if (lvgl_port_lock(-1)) {
            time_till_next_ms = lv_timer_handler();
            lvgl_port_unlock();
        }
        time_till_next_ms = MAX(time_till_next_ms, LVGL_TASK_MIN_DELAY_MS);
        time_till_next_ms = MIN(time_till_next_ms, LVGL_TASK_MAX_DELAY_MS);
        vTaskDelay(pdMS_TO_TICKS(time_till_next_ms));
    }
}

esp_err_t lvgl_port_init(esp_lcd_panel_handle_t panel)
{
    if (panel == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    s_lvgl_mux = xSemaphoreCreateRecursiveMutex();
    if (s_lvgl_mux == NULL) {
        return ESP_ERR_NO_MEM;
    }

    lv_init();

    s_display = lv_display_create(BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_display_set_user_data(s_display, panel);
    lv_display_set_color_format(s_display, LV_COLOR_FORMAT_RGB565);

    void *fb = NULL;
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_get_frame_buffer(panel, 1, &fb), TAG, "DPI fb");
    s_fb = (uint8_t *)fb;
    const size_t fb_sz = (size_t)BOARD_LCD_H_RES * BOARD_LCD_V_RES * sizeof(lv_color16_t);
    lv_display_set_buffers(s_display, s_fb, NULL, fb_sz, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(s_display, lvgl_flush_cb);
    lv_display_add_event_cb(s_display, rounder_flush_area_cb, LV_EVENT_INVALIDATE_AREA, NULL);

    const esp_timer_create_args_t tick_args = {
        .callback = &increase_lvgl_tick,
        .name = "lvgl_tick",
    };
    esp_timer_handle_t tick_timer = NULL;
    ESP_ERROR_CHECK(esp_timer_create(&tick_args, &tick_timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(tick_timer, LVGL_TICK_PERIOD_MS * 1000));

    ESP_LOGI(TAG, "LVGL ready  %dx%d RGB565  direct FB=%u  (task starts after home UI)",
             BOARD_LCD_H_RES, BOARD_LCD_V_RES, (unsigned)fb_sz);
    return ESP_OK;
}

esp_err_t lvgl_port_start(void)
{
    if (s_display == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    BaseType_t ok = xTaskCreatePinnedToCore(lvgl_port_task, "LVGL", LVGL_TASK_STACK_SIZE,
                                            NULL, LVGL_TASK_PRIORITY, NULL, LVGL_TASK_CORE);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "failed to create LVGL task");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "LVGL task pri=%d core=%d", LVGL_TASK_PRIORITY, LVGL_TASK_CORE);
    return ESP_OK;
}

static void lvgl_touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    uint16_t x = 0;
    uint16_t y = 0;
    uint8_t cnt = 0;
    esp_lcd_touch_handle_t tp = lv_indev_get_user_data(indev);

    if (tp == NULL) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    if (esp_lcd_touch_read_data(tp) != ESP_OK) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    if (esp_lcd_touch_get_coordinates(tp, &x, &y, NULL, &cnt, 1) && cnt > 0) {
        data->point.x = x;
        data->point.y = y;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

esp_err_t lvgl_port_add_touch(esp_lcd_touch_handle_t tp)
{
    if (s_display == NULL || tp == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!lvgl_port_lock(-1)) {
        return ESP_ERR_TIMEOUT;
    }
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(indev, s_display);
    lv_indev_set_user_data(indev, tp);
    lv_indev_set_read_cb(indev, lvgl_touch_read_cb);
    lvgl_port_unlock();

    ESP_LOGI(TAG, "LVGL touch indev ready (no cursor)");
    return ESP_OK;
}

void lvgl_port_refresh(void)
{
    if (s_display == NULL || s_lvgl_mux == NULL) {
        return;
    }
    if (lvgl_port_lock(-1)) {
        lv_refr_now(s_display);
        lvgl_port_unlock();
    }
}

bool lvgl_port_lock(int timeout_ms)
{
    TickType_t ticks = (timeout_ms < 0) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    return xSemaphoreTakeRecursive(s_lvgl_mux, ticks) == pdTRUE;
}

void lvgl_port_unlock(void)
{
    xSemaphoreGiveRecursive(s_lvgl_mux);
}

lv_display_t *lvgl_port_get_display(void)
{
    return s_display;
}
