#pragma once

#include "systems/phone/esp_brookesia_phone_app.hpp"
#include "bsp/esp-bsp.h"
#include "bsp_board_extra.h"
#include "driver/ppa.h"
#include "esp_lcd_touch.h"
#include "esp_lcd_types.h"
#include "driver/jpeg_decode.h"
#include "esp_jpeg_dec.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sdkconfig.h"
#include "usb/uvc_host.h"

namespace esp_brookesia::apps
{

    class Camera : public systems::phone::App
    {
    public:
        static Camera *requestInstance(bool use_status_bar = false, bool use_navigation_bar = false);
        ~Camera();

    protected:
        Camera(bool use_status_bar, bool use_navigation_bar);

        bool run(void) override;
        bool back(void) override;
        bool close(void) override;
        bool init(void) override;
        bool deinit(void) override;
        bool pause(void) override;
        bool resume(void) override;

    private:
        static Camera *_instance;

        static constexpr int CAMERA_BUFFER_COUNT = 2;
        static constexpr int PREVIEW_TASK_STACK_SIZE = 16 * 1024;
        static constexpr int UVC_FRAME_BUFFERS = 3;
        static constexpr int UVC_USB_URBS = 4;
        static constexpr int PREVIEW_TASK_PRIORITY = 8;
        static constexpr int SWIPE_EXIT_THRESHOLD = 180;

        lv_obj_t *_status_label = nullptr;
        lv_display_t *_display = nullptr;
        esp_lcd_panel_handle_t _display_panel = nullptr;
        ppa_client_handle_t _ppa_srm_handle = nullptr;
        esp_lcd_touch_handle_t _touch_handle = nullptr;

        TaskHandle_t _preview_task_handle = nullptr;
        TaskHandle_t _close_wait_task = nullptr;
        int _video_fd = -1;
        bool _video_driver_initialized = false;
        bool _preview_running = false;
        bool _dummy_enabled = false;
        bool _lvgl_paused = false;
        bool _touch_active = false;
        uint16_t _touch_start_x = 0;
        uint16_t _touch_start_y = 0;
        uint32_t _camera_width = 0;
        uint32_t _camera_height = 0;
        size_t _camera_buffer_size = 0;
        size_t _camera_buffer_lengths[CAMERA_BUFFER_COUNT] = {};
        size_t _data_cache_line_size = 64;
        void *_camera_buffers[CAMERA_BUFFER_COUNT] = {};
        void *_lcd_buffers[CONFIG_BSP_LCD_DPI_BUFFER_NUMS] = {};

        QueueHandle_t _uvc_frames = nullptr;
        uvc_host_stream_hdl_t _uvc_stream = nullptr;
        jpeg_decoder_handle_t _jpeg_hw = nullptr;
        jpeg_dec_handle_t _jpeg = nullptr;
        uint8_t *_jpeg_in = nullptr;
        size_t _jpeg_in_size = 0;
        uint8_t *_jpeg_out = nullptr;
        int _jpeg_out_size = 0;
        uint32_t _jpeg_out_w = 0;
        uint32_t _jpeg_out_h = 0;
        uint8_t *_yuy2_rgb = nullptr;
        size_t _yuy2_rgb_size = 0;
        volatile bool _uvc_disconnected = false;
        bool _wait_touch_active = false;
        uint16_t _wait_touch_x = 0;
        uint16_t _wait_touch_y = 0;

        bool startPreview();
        void requestStopPreview();
        esp_err_t initVideoDriver();
        esp_err_t openVideoDevice();
        esp_err_t setupCameraBuffers();
        esp_err_t startDummyPreview();
        void stopDummyPreview();
        void releaseCameraBuffers();
        bool shouldExitBySwipe();
        esp_err_t handleFrame();
        void previewTask();
        void setStatusText(const char *text);
        bool waitSwipeExit();
        bool chooseUvcFormat(uint8_t dev_addr, uint8_t stream_index, uvc_host_stream_format_t &format);
        esp_err_t openUvcStream(uvc_host_stream_format_t &format);
        void closeUvcStream();
        void drainUvcFrames();
        esp_err_t ensureJpegDecoder();
        void releaseJpegDecoder();
        esp_err_t decodeMjpeg(const uint8_t *data, size_t len, uint32_t &width, uint32_t &height);
        esp_err_t showRgbFrame(const uint8_t *src, uint32_t width, uint32_t height);
        esp_err_t handleUvcFrame(uvc_host_frame_t *frame);
        bool runUvcPreview();
        static bool uvcFrameCb(const uvc_host_frame_t *frame, void *user_ctx);
        static void uvcEventCb(const uvc_host_stream_event_data_t *event, void *user_ctx);
        static void waitTouchCb(lv_event_t *event);

        static void previewTaskEntry(void *arg);
    };

} // namespace esp_brookesia::apps
