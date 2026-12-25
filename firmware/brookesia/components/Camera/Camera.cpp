/*
 * SPDX-FileCopyrightText: 2023-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "Camera.hpp"
#include "lvgl.h"
#include "esp_brookesia.hpp"

#include "bsp/touch.h"
#include "esp_lib_utils.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_log.h"
#include "esp_lv_adapter.h"
#include "driver/jpeg_decode.h"
#include "esp_jpeg_dec.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "linux/videodev2.h"
#include "usb/uvc_host.h"
#include "UsbMsc.hpp"

#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#ifdef ESP_UTILS_LOG_TAG
#undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "BS:Camera"

LV_IMG_DECLARE(img_app_camera);

#define ALIGN_UP(num, align) (((num) + ((align) - 1)) & ~((align) - 1))

#if CONFIG_BSP_LCD_COLOR_FORMAT_RGB565
#define CAMERA_VIDEO_FMT V4L2_PIX_FMT_RGB565
#define CAMERA_PPA_COLOR_MODE PPA_SRM_COLOR_MODE_RGB565
#define CAMERA_BYTES_PER_PIXEL 2
#elif CONFIG_BSP_LCD_COLOR_FORMAT_RGB888
#define CAMERA_VIDEO_FMT V4L2_PIX_FMT_RGB24
#define CAMERA_PPA_COLOR_MODE PPA_SRM_COLOR_MODE_RGB888
#define CAMERA_BYTES_PER_PIXEL 3
#else
#error "Unsupported BSP LCD color format"
#endif

#ifdef CONFIG_CAMERA_OV5647_MIPI_RAW8_800x1280_50FPS
#define CAMERA_FALLBACK_CAPTURE_WIDTH  800
#define CAMERA_FALLBACK_CAPTURE_HEIGHT 1280
#else
#define CAMERA_FALLBACK_CAPTURE_WIDTH  BSP_LCD_H_RES
#define CAMERA_FALLBACK_CAPTURE_HEIGHT BSP_LCD_V_RES
#endif

namespace esp_brookesia::apps
{
    struct CoverCropConfig {
        uint32_t offset_x;
        uint32_t offset_y;
        uint32_t width;
        uint32_t height;
        float scale_x;
        float scale_y;
    };

    static CoverCropConfig computeCoverCrop(uint32_t src_w, uint32_t src_h, uint32_t dst_w, uint32_t dst_h)
    {
        CoverCropConfig crop = {
            .offset_x = 0,
            .offset_y = 0,
            .width = src_w,
            .height = src_h,
            .scale_x = 1.0f,
            .scale_y = 1.0f,
        };

        if (src_w == 0 || src_h == 0 || dst_w == 0 || dst_h == 0) {
            crop.width = crop.width ? crop.width : 1;
            crop.height = crop.height ? crop.height : 1;
            return crop;
        }

        if (static_cast<uint64_t>(src_w) * dst_h > static_cast<uint64_t>(src_h) * dst_w) {
            crop.width = static_cast<uint32_t>((static_cast<uint64_t>(src_h) * dst_w) / dst_h);
            crop.height = src_h;
        } else {
            crop.width = src_w;
            crop.height = static_cast<uint32_t>((static_cast<uint64_t>(src_w) * dst_h) / dst_w);
        }

        crop.width = crop.width ? crop.width : 1;
        crop.height = crop.height ? crop.height : 1;
        crop.offset_x = (src_w - crop.width) / 2;
        crop.offset_y = (src_h - crop.height) / 2;
        crop.scale_x = static_cast<float>(dst_w) / static_cast<float>(crop.width);
        crop.scale_y = static_cast<float>(dst_h) / static_cast<float>(crop.height);

        return crop;
    }

    Camera *Camera::_instance = nullptr;

    Camera *Camera::requestInstance(bool use_status_bar, bool use_navigation_bar)
    {
        if (_instance == nullptr)
        {
            _instance = new Camera(use_status_bar, use_navigation_bar);
        }
        return _instance;
    }

    Camera::Camera(bool use_status_bar, bool use_navigation_bar) : App("Camera", &img_app_camera, true, use_status_bar, use_navigation_bar)
    {
    }

    Camera::~Camera()
    {
        close();
    }

    bool Camera::run(void)
    {
        ESP_UTILS_LOGD("Run");

        bsp_display_lock(-1);
        lv_obj_clean(lv_scr_act());
        lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, LV_PART_MAIN);
        _status_label = lv_label_create(lv_scr_act());
        lv_label_set_text(_status_label, usb_uvc_camera_present() ? "USB camera" : "Insert USB camera");
        lv_obj_set_width(_status_label, BSP_LCD_H_RES);
        lv_obj_set_style_text_align(_status_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_text_font(_status_label, &lv_font_montserrat_30, LV_PART_MAIN);
        lv_obj_set_style_text_color(_status_label, lv_color_white(), LV_PART_MAIN);
        lv_obj_align(_status_label, LV_ALIGN_CENTER, 0, 0);
        lv_obj_add_flag(lv_scr_act(), LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(lv_scr_act(), waitTouchCb, LV_EVENT_PRESSED, this);
        lv_obj_add_event_cb(lv_scr_act(), waitTouchCb, LV_EVENT_PRESSING, this);
        bsp_display_unlock();

        if (!startPreview()) {
            bsp_display_lock(-1);
            if (_status_label) {
                lv_label_set_text(_status_label, "camera error");
            }
            bsp_display_unlock();
        }

        return true;
    }

    bool Camera::back(void)
    {
        ESP_UTILS_LOGD("Back");
        requestStopPreview();
        ESP_UTILS_CHECK_FALSE_RETURN(notifyCoreClosed(), false, "Notify core closed failed");
        return true;
    }

    bool Camera::close()
    {
        ESP_UTILS_LOGD("Close");
        requestStopPreview();

        bsp_display_lock(-1);
        if (_status_label) {
            lv_obj_del(_status_label);
            _status_label = nullptr;
        }
        bsp_display_unlock();
        return true;
    }

    bool Camera::init()
    {
        ESP_UTILS_LOGD("Init");
        return true;
    }

    bool Camera::deinit()
    {
        ESP_UTILS_LOGD("Deinit");
        return true;
    }

    bool Camera::pause()
    {
        ESP_UTILS_LOGD("Pause");
        requestStopPreview();
        return true;
    }

    bool Camera::resume()
    {
        ESP_UTILS_LOGD("Resume");
        return true;
    }

    bool Camera::startPreview()
    {
        if (_preview_task_handle) {
            return true;
        }

        _preview_running = true;
        BaseType_t ret = xTaskCreatePinnedToCore(
            previewTaskEntry,
            "camera_preview",
            PREVIEW_TASK_STACK_SIZE,
            this,
            PREVIEW_TASK_PRIORITY,
            &_preview_task_handle,
            1);

        if (ret != pdPASS) {
            _preview_running = false;
            _preview_task_handle = nullptr;
            ESP_LOGE(ESP_UTILS_LOG_TAG, "Create camera preview task failed");
            return false;
        }

        return true;
    }

    void Camera::requestStopPreview()
    {
        if (!_preview_task_handle) {
            stopDummyPreview();
            releaseCameraBuffers();
            return;
        }

        if (xTaskGetCurrentTaskHandle() == _preview_task_handle) {
            _preview_running = false;
            return;
        }

        _preview_running = false;
        _close_wait_task = xTaskGetCurrentTaskHandle();
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(800));
        _close_wait_task = nullptr;
    }

    esp_err_t Camera::initVideoDriver()
    {
        if (_video_driver_initialized) {
            return ESP_OK;
        }

        esp_video_init_csi_config_t csi_config[] = {
            {
                .sccb_config = {
                    .init_sccb = false,
                    .i2c_handle = bsp_i2c_get_handle(),
                    .freq = CONFIG_BSP_I2C_CLK_SPEED_HZ,
                },
                .reset_pin = -1,
                .pwdn_pin = -1,
            },
        };

        esp_video_init_config_t cam_config = {
            .csi = csi_config,
        };

        esp_err_t ret = esp_video_init(&cam_config);
        if (ret == ESP_OK || ret == ESP_ERR_INVALID_STATE) {
            _video_driver_initialized = true;
            return ESP_OK;
        }

        ESP_LOGE(ESP_UTILS_LOG_TAG, "esp_video_init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    esp_err_t Camera::openVideoDevice()
    {
        if (_video_fd >= 0) {
            return ESP_OK;
        }

        _video_fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDONLY);
        if (_video_fd < 0) {
            ESP_LOGE(ESP_UTILS_LOG_TAG, "Open %s failed", ESP_VIDEO_MIPI_CSI_DEVICE_NAME);
            return ESP_FAIL;
        }

        struct v4l2_capability capability = {};
        if (ioctl(_video_fd, VIDIOC_QUERYCAP, &capability) != 0) {
            ESP_LOGE(ESP_UTILS_LOG_TAG, "VIDIOC_QUERYCAP failed");
            ::close(_video_fd);
            _video_fd = -1;
            return ESP_FAIL;
        }

        struct v4l2_format format = {};
        auto set_capture_format = [&](uint32_t width, uint32_t height) -> bool {
            memset(&format, 0, sizeof(format));
            format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            format.fmt.pix.width = width;
            format.fmt.pix.height = height;
            format.fmt.pix.pixelformat = CAMERA_VIDEO_FMT;

            return ioctl(_video_fd, VIDIOC_S_FMT, &format) == 0;
        };

        // Prefer the panel size when the sensor supports it. Some camera modes are
        // fixed by Kconfig, so fall back to the known native capture mode and adapt
        // the preview to the LCD with PPA.
        if (!set_capture_format(BSP_LCD_H_RES, BSP_LCD_V_RES)) {
            ESP_LOGW(
                ESP_UTILS_LOG_TAG,
                "VIDIOC_S_FMT %" PRIu32 "x%" PRIu32 " failed, trying fallback %" PRIu32 "x%" PRIu32,
                static_cast<uint32_t>(BSP_LCD_H_RES),
                static_cast<uint32_t>(BSP_LCD_V_RES),
                static_cast<uint32_t>(CAMERA_FALLBACK_CAPTURE_WIDTH),
                static_cast<uint32_t>(CAMERA_FALLBACK_CAPTURE_HEIGHT)
            );
            if (!set_capture_format(CAMERA_FALLBACK_CAPTURE_WIDTH, CAMERA_FALLBACK_CAPTURE_HEIGHT)) {
                ESP_LOGE(
                    ESP_UTILS_LOG_TAG,
                    "VIDIOC_S_FMT fallback %" PRIu32 "x%" PRIu32 " failed",
                    static_cast<uint32_t>(CAMERA_FALLBACK_CAPTURE_WIDTH),
                    static_cast<uint32_t>(CAMERA_FALLBACK_CAPTURE_HEIGHT)
                );
                ::close(_video_fd);
                _video_fd = -1;
                return ESP_FAIL;
            }
        }

        memset(&format, 0, sizeof(format));
        format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if (ioctl(_video_fd, VIDIOC_G_FMT, &format) != 0) {
            ESP_LOGE(ESP_UTILS_LOG_TAG, "VIDIOC_G_FMT failed");
            ::close(_video_fd);
            _video_fd = -1;
            return ESP_FAIL;
        }

        _camera_width = format.fmt.pix.width;
        _camera_height = format.fmt.pix.height;
        _camera_buffer_size = _camera_width * _camera_height * CAMERA_BYTES_PER_PIXEL;
        ESP_LOGI(ESP_UTILS_LOG_TAG, "Camera format: %" PRIu32 "x%" PRIu32, _camera_width, _camera_height);

        return ESP_OK;
    }

    esp_err_t Camera::setupCameraBuffers()
    {
#ifdef CONFIG_CACHE_L2_CACHE_LINE_SIZE
        _data_cache_line_size = CONFIG_CACHE_L2_CACHE_LINE_SIZE;
#else
        _data_cache_line_size = 64;
#endif

        struct v4l2_requestbuffers req = {};
        req.count = CAMERA_BUFFER_COUNT;
        req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        req.memory = V4L2_MEMORY_USERPTR;

        if (ioctl(_video_fd, VIDIOC_REQBUFS, &req) != 0) {
            ESP_LOGE(ESP_UTILS_LOG_TAG, "VIDIOC_REQBUFS failed");
            return ESP_FAIL;
        }

        for (int i = 0; i < CAMERA_BUFFER_COUNT; i++) {
            struct v4l2_buffer buf = {};
            buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            buf.memory = V4L2_MEMORY_USERPTR;
            buf.index = i;

            if (ioctl(_video_fd, VIDIOC_QUERYBUF, &buf) != 0) {
                ESP_LOGE(ESP_UTILS_LOG_TAG, "VIDIOC_QUERYBUF %d failed", i);
                return ESP_FAIL;
            }

            size_t alloc_size = buf.length ? buf.length : _camera_buffer_size;
            _camera_buffer_lengths[i] = alloc_size;
            _camera_buffers[i] = heap_caps_aligned_calloc(_data_cache_line_size, 1, alloc_size, MALLOC_CAP_SPIRAM);
            if (!_camera_buffers[i]) {
                ESP_LOGE(ESP_UTILS_LOG_TAG, "Camera buffer %d allocation failed", i);
                return ESP_ERR_NO_MEM;
            }

            buf.m.userptr = (unsigned long)_camera_buffers[i];
            buf.length = alloc_size;

            if (ioctl(_video_fd, VIDIOC_QBUF, &buf) != 0) {
                ESP_LOGE(ESP_UTILS_LOG_TAG, "VIDIOC_QBUF %d failed", i);
                return ESP_FAIL;
            }
        }

        return ESP_OK;
    }

    esp_err_t Camera::startDummyPreview()
    {
        _display = lv_display_get_default();
        ESP_RETURN_ON_FALSE(_display != nullptr, ESP_ERR_INVALID_STATE, ESP_UTILS_LOG_TAG, "LVGL display is not ready");

        _display_panel = bsp_display_get_panel_handle();
        ESP_RETURN_ON_FALSE(_display_panel != nullptr, ESP_ERR_INVALID_STATE, ESP_UTILS_LOG_TAG, "LCD panel is not ready");

#if CONFIG_BSP_LCD_DPI_BUFFER_NUMS >= 3
        ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_get_frame_buffer(_display_panel, CONFIG_BSP_LCD_DPI_BUFFER_NUMS, &_lcd_buffers[0], &_lcd_buffers[1], &_lcd_buffers[2]), ESP_UTILS_LOG_TAG, "Get LCD frame buffers failed");
#elif CONFIG_BSP_LCD_DPI_BUFFER_NUMS == 2
        ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_get_frame_buffer(_display_panel, CONFIG_BSP_LCD_DPI_BUFFER_NUMS, &_lcd_buffers[0], &_lcd_buffers[1]), ESP_UTILS_LOG_TAG, "Get LCD frame buffers failed");
#else
#error "Camera preview needs at least two LCD frame buffers"
#endif

        if (_ppa_srm_handle == nullptr) {
            ppa_client_config_t ppa_srm_config = {
                .oper_type = PPA_OPERATION_SRM,
            };
            ESP_RETURN_ON_ERROR(ppa_register_client(&ppa_srm_config, &_ppa_srm_handle), ESP_UTILS_LOG_TAG, "Register PPA SRM failed");
        }

        _touch_handle = bsp_touch_get_handle();
        ESP_RETURN_ON_FALSE(_touch_handle != nullptr, ESP_ERR_INVALID_STATE, ESP_UTILS_LOG_TAG, "Touch handle is not ready");

#ifdef CONFIG_CACHE_L2_CACHE_LINE_SIZE
        _data_cache_line_size = CONFIG_CACHE_L2_CACHE_LINE_SIZE;
#endif
        for (int i = 0; i < CONFIG_BSP_LCD_DPI_BUFFER_NUMS; i++) {
            if (_lcd_buffers[i]) {
                memset(_lcd_buffers[i], 0, BSP_LCD_H_RES * BSP_LCD_V_RES * CAMERA_BYTES_PER_PIXEL);
            }
        }

        ESP_RETURN_ON_ERROR(esp_lv_adapter_set_dummy_draw(_display, true), ESP_UTILS_LOG_TAG, "Enable dummy draw failed");
        _dummy_enabled = true;

        ESP_RETURN_ON_ERROR(esp_lv_adapter_pause(-1), ESP_UTILS_LOG_TAG, "Pause LVGL failed");
        _lvgl_paused = true;

        return ESP_OK;
    }

    void Camera::stopDummyPreview()
    {
        if (_lvgl_paused) {
            esp_lv_adapter_resume();
            _lvgl_paused = false;
        }

        if (_dummy_enabled && _display) {
            esp_lv_adapter_set_dummy_draw(_display, false);
            _dummy_enabled = false;
        }

        _touch_handle = nullptr;
        _touch_active = false;
    }

    void Camera::releaseCameraBuffers()
    {
        for (int i = 0; i < CAMERA_BUFFER_COUNT; i++) {
            if (_camera_buffers[i]) {
                heap_caps_free(_camera_buffers[i]);
                _camera_buffers[i] = nullptr;
            }
            _camera_buffer_lengths[i] = 0;
        }

        if (_video_fd >= 0) {
            ::close(_video_fd);
            _video_fd = -1;
        }
    }

    bool Camera::shouldExitBySwipe()
    {
        if (!_touch_handle) {
            return false;
        }

        esp_lcd_touch_read_data(_touch_handle);

        esp_lcd_touch_point_data_t points[1] = {};
        uint8_t point_num = 0;
        esp_err_t ret = esp_lcd_touch_get_data(_touch_handle, points, &point_num, 1);

        if (ret != ESP_OK || point_num == 0) {
            _touch_active = false;
            return false;
        }

        if (!_touch_active) {
            _touch_active = true;
            _touch_start_x = points[0].x;
            _touch_start_y = points[0].y;
            return false;
        }

        int dx = abs((int)points[0].x - (int)_touch_start_x);
        int dy = abs((int)points[0].y - (int)_touch_start_y);
        return dx > SWIPE_EXIT_THRESHOLD || dy > SWIPE_EXIT_THRESHOLD;
    }

    esp_err_t Camera::handleFrame()
    {
        struct v4l2_buffer v4l2_buf = {};
        v4l2_buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        v4l2_buf.memory = V4L2_MEMORY_USERPTR;

        if (ioctl(_video_fd, VIDIOC_DQBUF, &v4l2_buf) != 0) {
            ESP_LOGE(ESP_UTILS_LOG_TAG, "VIDIOC_DQBUF failed");
            return ESP_FAIL;
        }

        uint8_t buffer_index = v4l2_buf.index % CONFIG_BSP_LCD_DPI_BUFFER_NUMS;
        const uint32_t display_w = BSP_LCD_H_RES;
        const uint32_t display_h = BSP_LCD_V_RES;
        CoverCropConfig crop = computeCoverCrop(_camera_width, _camera_height, display_w, display_h);

        ppa_srm_oper_config_t srm_config = {};
        srm_config.in.buffer = _camera_buffers[v4l2_buf.index];
        srm_config.in.pic_w = _camera_width;
        srm_config.in.pic_h = _camera_height;
        srm_config.in.block_w = crop.width;
        srm_config.in.block_h = crop.height;
        srm_config.in.block_offset_x = crop.offset_x;
        srm_config.in.block_offset_y = crop.offset_y;
        srm_config.in.srm_cm = CAMERA_PPA_COLOR_MODE;

        srm_config.out.buffer = _lcd_buffers[buffer_index];
        srm_config.out.buffer_size = ALIGN_UP(display_w * display_h * CAMERA_BYTES_PER_PIXEL, _data_cache_line_size);
        srm_config.out.pic_w = display_w;
        srm_config.out.pic_h = display_h;
        srm_config.out.block_offset_x = 0;
        srm_config.out.block_offset_y = 0;
        srm_config.out.srm_cm = CAMERA_PPA_COLOR_MODE;

        srm_config.rotation_angle = PPA_SRM_ROTATION_ANGLE_0;
        srm_config.scale_x = crop.scale_x;
        srm_config.scale_y = crop.scale_y;
        srm_config.mirror_x = 0;
        srm_config.mirror_y = 0;
        srm_config.rgb_swap = 0;
        srm_config.byte_swap = 0;
        srm_config.mode = PPA_TRANS_MODE_BLOCKING;

        esp_err_t ret = ppa_do_scale_rotate_mirror(_ppa_srm_handle, &srm_config);
        if (ret == ESP_OK && _dummy_enabled) {
            ret = esp_lv_adapter_dummy_draw_blit(
                _display,
                0,
                0,
                display_w,
                display_h,
                _lcd_buffers[buffer_index],
                true);
        }

        v4l2_buf.m.userptr = (unsigned long)_camera_buffers[v4l2_buf.index];
        v4l2_buf.length = _camera_buffer_lengths[v4l2_buf.index];
        if (ioctl(_video_fd, VIDIOC_QBUF, &v4l2_buf) != 0) {
            ESP_LOGE(ESP_UTILS_LOG_TAG, "VIDIOC_QBUF failed");
            return ESP_FAIL;
        }

        return ret;
    }

    void Camera::setStatusText(const char *text)
    {
        if (_dummy_enabled || !text) {
            return;
        }
        bsp_display_lock(-1);
        if (_status_label) {
            lv_label_set_text(_status_label, text);
        }
        bsp_display_unlock();
    }

    bool Camera::waitSwipeExit()
    {
        return false;
    }

    void Camera::waitTouchCb(lv_event_t *event)
    {
        Camera *self = static_cast<Camera *>(lv_event_get_user_data(event));
        if (!self || self->_dummy_enabled || !self->_preview_running) {
            return;
        }
        lv_indev_t *indev = lv_indev_active();
        if (!indev) {
            return;
        }
        lv_point_t point = {};
        lv_indev_get_point(indev, &point);
        if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
            self->_wait_touch_active = true;
            self->_wait_touch_x = point.x;
            self->_wait_touch_y = point.y;
            return;
        }
        if (!self->_wait_touch_active) {
            return;
        }
        int dx = abs((int)point.x - (int)self->_wait_touch_x);
        int dy = abs((int)point.y - (int)self->_wait_touch_y);
        if (dx > SWIPE_EXIT_THRESHOLD || dy > SWIPE_EXIT_THRESHOLD) {
            self->_preview_running = false;
            self->notifyCoreClosed();
        }
    }

    bool Camera::chooseUvcFormat(uint8_t dev_addr, uint8_t stream_index, uvc_host_stream_format_t &format)
    {
        size_t count = 0;
        if (uvc_host_get_frame_list(dev_addr, stream_index, nullptr, &count) != ESP_OK || count == 0) {
            format = {
                .h_res = 1920,
                .v_res = 1080,
                .fps = 30,
                .format = UVC_VS_FORMAT_MJPEG,
            };
            return true;
        }

        uvc_host_frame_info_t *list = static_cast<uvc_host_frame_info_t *>(
            calloc(count, sizeof(uvc_host_frame_info_t)));
        if (!list) {
            return false;
        }
        size_t filled = count;
        if (uvc_host_get_frame_list(dev_addr, stream_index,
                                    (uvc_host_frame_info_t (*)[])list, &filled) != ESP_OK) {
            free(list);
            return false;
        }

        const uvc_host_frame_info_t *best = nullptr;
        int best_score = INT32_MAX;
        for (size_t i = 0; i < filled; i++) {
            if (list[i].format != UVC_VS_FORMAT_MJPEG && list[i].format != UVC_VS_FORMAT_YUY2) {
                continue;
            }
            int score = abs((int)list[i].h_res - 1920) + abs((int)list[i].v_res - 1080);
            if (list[i].format != UVC_VS_FORMAT_MJPEG) {
                score += 100000;
            }
            if (!best || score < best_score) {
                best = &list[i];
                best_score = score;
            }
        }
        if (!best) {
            free(list);
            return false;
        }

        float fps = 30.0f;
        if (best->default_interval) {
            fps = 10000000.0f / static_cast<float>(best->default_interval);
            if (fps > 30.0f) {
                fps = 30.0f;
            }
            if (fps < 1.0f) {
                fps = 30.0f;
            }
        }
        format = {
            .h_res = best->h_res,
            .v_res = best->v_res,
            .fps = fps,
            .format = best->format,
        };
        ESP_LOGI(ESP_UTILS_LOG_TAG, "USB camera format %ux%u %.1ffps %s",
                 format.h_res, format.v_res, format.fps,
                 format.format == UVC_VS_FORMAT_MJPEG ? "MJPEG" : "YUY2");
        free(list);
        return true;
    }

    bool Camera::uvcFrameCb(const uvc_host_frame_t *frame, void *user_ctx)
    {
        Camera *self = static_cast<Camera *>(user_ctx);
        if (!self || !self->_preview_running || !self->_uvc_frames) {
            return true;
        }
        if (xQueueSend(self->_uvc_frames, &frame, 0) != pdPASS) {
            uvc_host_frame_t *stale = nullptr;
            if (xQueueReceive(self->_uvc_frames, &stale, 0) == pdPASS && self->_uvc_stream) {
                uvc_host_frame_return(self->_uvc_stream, stale);
            }
            if (xQueueSend(self->_uvc_frames, &frame, 0) != pdPASS) {
                return true;
            }
        }
        return false;
    }

    void Camera::uvcEventCb(const uvc_host_stream_event_data_t *event, void *user_ctx)
    {
        Camera *self = static_cast<Camera *>(user_ctx);
        if (!self || !event) {
            return;
        }
        if (event->type == UVC_HOST_DEVICE_DISCONNECTED) {
            self->_uvc_disconnected = true;
            ESP_LOGW(ESP_UTILS_LOG_TAG, "USB camera disconnected");
        } else if (event->type == UVC_HOST_FRAME_BUFFER_OVERFLOW) {
            ESP_LOGW(ESP_UTILS_LOG_TAG, "USB camera frame overflow");
        }
    }

    esp_err_t Camera::openUvcStream(uvc_host_stream_format_t &format)
    {
        if (!_uvc_frames) {
            _uvc_frames = xQueueCreate(UVC_FRAME_BUFFERS, sizeof(uvc_host_frame_t *));
            if (!_uvc_frames) {
                return ESP_ERR_NO_MEM;
            }
        }

        uint8_t addr = 0;
        uint8_t stream_index = 0;
        if (!usb_uvc_camera_info(&addr, &stream_index)) {
            return ESP_ERR_NOT_FOUND;
        }

        if (!chooseUvcFormat(addr, stream_index, format)) {
            format = {
                .h_res = 1920,
                .v_res = 1080,
                .fps = 30,
                .format = UVC_VS_FORMAT_MJPEG,
            };
        }

        uvc_host_stream_config_t config = {};
        config.event_cb = uvcEventCb;
        config.frame_cb = uvcFrameCb;
        config.user_ctx = this;
        config.usb.dev_addr = UVC_HOST_ANY_DEV_ADDR;
        config.usb.vid = UVC_HOST_ANY_VID;
        config.usb.pid = UVC_HOST_ANY_PID;
        config.usb.uvc_stream_index = stream_index;
        config.vs_format = format;
        config.advanced.number_of_frame_buffers = UVC_FRAME_BUFFERS;
        config.advanced.frame_size = 0;
        config.advanced.frame_heap_caps = MALLOC_CAP_SPIRAM;
        /* Keep URB RAM modest: oversized pools fail usb_host_transfer_alloc() and
         * the UVC driver can assert while cleaning up a partial allocation. */
        config.advanced.number_of_urbs = UVC_USB_URBS;
        config.advanced.urb_size = 0;

        _uvc_disconnected = false;
        _uvc_stream = nullptr;

        uvc_host_stream_format_t candidates[3] = {};
        size_t candidate_count = 0;
        candidates[candidate_count++] = format;
        if (format.h_res != 1280 || format.v_res != 720) {
            candidates[candidate_count++] = {
                .h_res = 1280,
                .v_res = 720,
                .fps = 30,
                .format = UVC_VS_FORMAT_MJPEG,
            };
        }
        if (format.h_res != 640 || format.v_res != 480) {
            candidates[candidate_count++] = {
                .h_res = 640,
                .v_res = 480,
                .fps = 30,
                .format = UVC_VS_FORMAT_MJPEG,
            };
        }

        esp_err_t err = ESP_ERR_NOT_FOUND;
        for (size_t i = 0; i < candidate_count && err != ESP_OK; i++) {
            format = candidates[i];
            config.vs_format = format;
            _uvc_stream = nullptr;
            err = uvc_host_stream_open(&config, pdMS_TO_TICKS(2000), &_uvc_stream);
            if (err != ESP_OK) {
                ESP_LOGW(ESP_UTILS_LOG_TAG, "USB camera open %ux%u failed: %s",
                         format.h_res, format.v_res, esp_err_to_name(err));
                vTaskDelay(pdMS_TO_TICKS(100));
            }
        }
        if (err != ESP_OK) {
            _uvc_stream = nullptr;
            return err;
        }

        err = uvc_host_stream_start(_uvc_stream);
        if (err != ESP_OK) {
            ESP_LOGW(ESP_UTILS_LOG_TAG, "USB camera start failed: %s", esp_err_to_name(err));
            closeUvcStream();
        }
        return err;
    }

    void Camera::drainUvcFrames()
    {
        if (!_uvc_frames || !_uvc_stream) {
            return;
        }
        uvc_host_frame_t *frame = nullptr;
        while (xQueueReceive(_uvc_frames, &frame, 0) == pdPASS) {
            uvc_host_frame_return(_uvc_stream, frame);
        }
    }

    void Camera::closeUvcStream()
    {
        if (_uvc_stream) {
            uvc_host_stream_stop(_uvc_stream);
        }
        drainUvcFrames();
        if (_uvc_stream) {
            esp_err_t err = uvc_host_stream_close(_uvc_stream);
            if (err != ESP_OK) {
                drainUvcFrames();
                err = uvc_host_stream_close(_uvc_stream);
            }
            if (err != ESP_OK) {
                ESP_LOGW(ESP_UTILS_LOG_TAG, "USB camera close: %s", esp_err_to_name(err));
            }
            _uvc_stream = nullptr;
        }
        if (_uvc_frames) {
            vQueueDelete(_uvc_frames);
            _uvc_frames = nullptr;
        }
    }

    esp_err_t Camera::ensureJpegDecoder()
    {
        if (_jpeg_hw || _jpeg) {
            return ESP_OK;
        }
        jpeg_decode_engine_cfg_t engine = {
            .intr_priority = 0,
            .timeout_ms = 80,
        };
        if (jpeg_new_decoder_engine(&engine, &_jpeg_hw) == ESP_OK) {
            return ESP_OK;
        }
        _jpeg_hw = nullptr;
        jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
        config.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
        return jpeg_dec_open(&config, &_jpeg) == JPEG_ERR_OK ? ESP_OK : ESP_FAIL;
    }

    void Camera::releaseJpegDecoder()
    {
        if (_jpeg_hw) {
            jpeg_del_decoder_engine(_jpeg_hw);
            _jpeg_hw = nullptr;
        }
        if (_jpeg) {
            jpeg_dec_close(_jpeg);
            _jpeg = nullptr;
        }
        if (_jpeg_in) {
            heap_caps_free(_jpeg_in);
            _jpeg_in = nullptr;
            _jpeg_in_size = 0;
        }
        if (_jpeg_out) {
            heap_caps_free(_jpeg_out);
            _jpeg_out = nullptr;
            _jpeg_out_size = 0;
        }
        _jpeg_out_w = 0;
        _jpeg_out_h = 0;
        if (_yuy2_rgb) {
            heap_caps_free(_yuy2_rgb);
            _yuy2_rgb = nullptr;
            _yuy2_rgb_size = 0;
        }
    }

    esp_err_t Camera::decodeMjpeg(const uint8_t *data, size_t len, uint32_t &width, uint32_t &height)
    {
        ESP_RETURN_ON_ERROR(ensureJpegDecoder(), ESP_UTILS_LOG_TAG, "JPEG decoder failed");
        if (!data || len < 4 || data[0] != 0xFF || data[1] != 0xD8) {
            return ESP_ERR_INVALID_ARG;
        }

        if (_jpeg_hw) {
            jpeg_decode_picture_info_t info = {};
            ESP_RETURN_ON_ERROR(jpeg_decoder_get_info(data, len, &info), ESP_UTILS_LOG_TAG, "JPEG header failed");
            if (info.width == 0 || info.height == 0) {
                return ESP_FAIL;
            }
            width = info.width;
            height = info.height;
            uint32_t aligned_w = ALIGN_UP(info.width, 16);
            uint32_t aligned_h = ALIGN_UP(info.height, 16);
            size_t out_need = static_cast<size_t>(aligned_w) * aligned_h * CAMERA_BYTES_PER_PIXEL;

            if (!_jpeg_in || _jpeg_in_size < len) {
                jpeg_decode_memory_alloc_cfg_t in_cfg = {
                    .buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER,
                };
                size_t allocated = 0;
                uint8_t *next = static_cast<uint8_t *>(jpeg_alloc_decoder_mem(len, &in_cfg, &allocated));
                ESP_RETURN_ON_FALSE(next != nullptr, ESP_ERR_NO_MEM, ESP_UTILS_LOG_TAG, "JPEG input alloc failed");
                heap_caps_free(_jpeg_in);
                _jpeg_in = next;
                _jpeg_in_size = allocated;
            }
            if (!_jpeg_out || static_cast<size_t>(_jpeg_out_size) < out_need) {
                jpeg_decode_memory_alloc_cfg_t out_cfg = {
                    .buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER,
                };
                size_t allocated = 0;
                uint8_t *next = static_cast<uint8_t *>(jpeg_alloc_decoder_mem(out_need, &out_cfg, &allocated));
                ESP_RETURN_ON_FALSE(next != nullptr, ESP_ERR_NO_MEM, ESP_UTILS_LOG_TAG, "JPEG output alloc failed");
                heap_caps_free(_jpeg_out);
                _jpeg_out = next;
                _jpeg_out_size = static_cast<int>(allocated);
            }

            memcpy(_jpeg_in, data, len);
            jpeg_decode_cfg_t decode_cfg = {
                .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
                .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,
                .conv_std = JPEG_YUV_RGB_CONV_STD_BT601,
            };
            uint32_t out_size = 0;
            ESP_RETURN_ON_ERROR(
                jpeg_decoder_process(_jpeg_hw, &decode_cfg, _jpeg_in, len, _jpeg_out, _jpeg_out_size, &out_size),
                ESP_UTILS_LOG_TAG, "JPEG decode failed");
            _jpeg_out_w = aligned_w;
            _jpeg_out_h = aligned_h;
            return ESP_OK;
        }

        jpeg_dec_io_t io = {
            .inbuf = const_cast<uint8_t *>(data),
            .inbuf_len = static_cast<int>(len),
            .outbuf = nullptr,
        };
        jpeg_dec_header_info_t info = {};
        if (jpeg_dec_parse_header(_jpeg, &io, &info) != JPEG_ERR_OK || info.width == 0 || info.height == 0) {
            return ESP_FAIL;
        }
        int out_len = 0;
        if (jpeg_dec_get_outbuf_len(_jpeg, &out_len) != JPEG_ERR_OK || out_len <= 0) {
            return ESP_FAIL;
        }
        if (!_jpeg_out || _jpeg_out_size < out_len) {
            heap_caps_free(_jpeg_out);
            _jpeg_out = static_cast<uint8_t *>(
                heap_caps_aligned_calloc(16, 1, ALIGN_UP(out_len, 16), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
            _jpeg_out_size = _jpeg_out ? ALIGN_UP(out_len, 16) : 0;
        }
        if (!_jpeg_out) {
            return ESP_ERR_NO_MEM;
        }
        io.outbuf = _jpeg_out;
        if (jpeg_dec_process(_jpeg, &io) != JPEG_ERR_OK) {
            return ESP_FAIL;
        }
        width = info.width;
        height = info.height;
        _jpeg_out_w = info.width;
        _jpeg_out_h = info.height;
        return ESP_OK;
    }

    esp_err_t Camera::showRgbFrame(const uint8_t *src, uint32_t width, uint32_t height)
    {
        if (!src || width == 0 || height == 0 || !_dummy_enabled) {
            return ESP_ERR_INVALID_STATE;
        }

        static int lcd_index = 0;
        lcd_index = (lcd_index + 1) % CONFIG_BSP_LCD_DPI_BUFFER_NUMS;
        const uint32_t display_w = BSP_LCD_H_RES;
        const uint32_t display_h = BSP_LCD_V_RES;
        uint32_t target_w = display_w;
        uint32_t target_h = (static_cast<uint64_t>(height) * display_w) / width;
        if (target_h > display_h) {
            target_h = display_h;
            target_w = (static_cast<uint64_t>(width) * display_h) / height;
        }
        if (target_w == 0) {
            target_w = 1;
        }
        if (target_h == 0) {
            target_h = 1;
        }
        uint32_t offset_x = (display_w - target_w) / 2;
        uint32_t offset_y = (display_h - target_h) / 2;

        ppa_srm_oper_config_t srm = {};
        const uint32_t src_w = (src == _jpeg_out && _jpeg_out_w) ? _jpeg_out_w : width;
        const uint32_t src_h = (src == _jpeg_out && _jpeg_out_h) ? _jpeg_out_h : height;
        srm.in.buffer = src;
        srm.in.pic_w = src_w;
        srm.in.pic_h = src_h;
        srm.in.block_w = width;
        srm.in.block_h = height;
        srm.in.srm_cm = CAMERA_PPA_COLOR_MODE;
        srm.out.buffer = _lcd_buffers[lcd_index];
        srm.out.buffer_size = ALIGN_UP(display_w * display_h * CAMERA_BYTES_PER_PIXEL, _data_cache_line_size);
        srm.out.pic_w = display_w;
        srm.out.pic_h = display_h;
        srm.out.block_offset_x = offset_x;
        srm.out.block_offset_y = offset_y;
        srm.out.srm_cm = CAMERA_PPA_COLOR_MODE;
        srm.rotation_angle = PPA_SRM_ROTATION_ANGLE_0;
        srm.scale_x = static_cast<float>(target_w) / static_cast<float>(width);
        srm.scale_y = static_cast<float>(target_h) / static_cast<float>(height);
        srm.mode = PPA_TRANS_MODE_BLOCKING;

        esp_err_t ret = ppa_do_scale_rotate_mirror(_ppa_srm_handle, &srm);
        if (ret != ESP_OK) {
            return ret;
        }
        return esp_lv_adapter_dummy_draw_blit(_display, 0, 0, display_w, display_h, _lcd_buffers[lcd_index], true);
    }

    static uint8_t clampByte(int value)
    {
        if (value < 0) {
            return 0;
        }
        if (value > 255) {
            return 255;
        }
        return static_cast<uint8_t>(value);
    }

    esp_err_t Camera::handleUvcFrame(uvc_host_frame_t *frame)
    {
        if (!frame || !frame->data || frame->data_len == 0) {
            return ESP_ERR_INVALID_ARG;
        }

        if (frame->vs_format.format == UVC_VS_FORMAT_MJPEG) {
            uint32_t width = 0;
            uint32_t height = 0;
            ESP_RETURN_ON_ERROR(decodeMjpeg(frame->data, frame->data_len, width, height),
                                ESP_UTILS_LOG_TAG, "USB camera JPEG failed");
            return showRgbFrame(_jpeg_out, width, height);
        }

        if (frame->vs_format.format == UVC_VS_FORMAT_YUY2) {
            uint32_t width = frame->vs_format.h_res;
            uint32_t height = frame->vs_format.v_res;
            size_t need = static_cast<size_t>(width) * height * CAMERA_BYTES_PER_PIXEL;
            if (frame->data_len < static_cast<size_t>(width) * height * 2 || width == 0 || height == 0) {
                return ESP_ERR_INVALID_SIZE;
            }
            if (!_yuy2_rgb || _yuy2_rgb_size < need) {
                heap_caps_free(_yuy2_rgb);
                _yuy2_rgb = static_cast<uint8_t *>(
                    heap_caps_aligned_calloc(16, 1, need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                _yuy2_rgb_size = _yuy2_rgb ? need : 0;
            }
            if (!_yuy2_rgb) {
                return ESP_ERR_NO_MEM;
            }
            uint16_t *dst = reinterpret_cast<uint16_t *>(_yuy2_rgb);
            const uint8_t *src = frame->data;
            for (uint32_t i = 0; i < width * height; i += 2) {
                int y0 = src[0];
                int u = src[1] - 128;
                int y1 = src[2];
                int v = src[3] - 128;
                src += 4;
                int r0 = y0 + ((359 * v) >> 8);
                int g0 = y0 - ((88 * u + 183 * v) >> 8);
                int b0 = y0 + ((454 * u) >> 8);
                int r1 = y1 + ((359 * v) >> 8);
                int g1 = y1 - ((88 * u + 183 * v) >> 8);
                int b1 = y1 + ((454 * u) >> 8);
                dst[i] = (uint16_t)(((clampByte(r0) & 0xF8) << 8) | ((clampByte(g0) & 0xFC) << 3) | (clampByte(b0) >> 3));
                if (i + 1 < width * height) {
                    dst[i + 1] = (uint16_t)(((clampByte(r1) & 0xF8) << 8) | ((clampByte(g1) & 0xFC) << 3) | (clampByte(b1) >> 3));
                }
            }
            return showRgbFrame(_yuy2_rgb, width, height);
        }

        return ESP_ERR_NOT_SUPPORTED;
    }

    bool Camera::runUvcPreview()
    {
        uvc_host_stream_format_t format = {};
        setStatusText(usb_uvc_camera_present() ? "USB camera" : "Insert USB camera");

        while (_preview_running && !_uvc_stream) {
            if (openUvcStream(format) == ESP_OK) {
                break;
            }
            setStatusText("Insert USB camera");
            vTaskDelay(pdMS_TO_TICKS(300));
        }
        if (!_preview_running || !_uvc_stream) {
            closeUvcStream();
            return false;
        }

        if (startDummyPreview() != ESP_OK) {
            closeUvcStream();
            return false;
        }

        ESP_LOGI(ESP_UTILS_LOG_TAG, "USB camera preview started %ux%u %.0ffps",
                 format.h_res, format.v_res, format.fps);
        bool swiped = false;
        while (_preview_running && !_uvc_disconnected) {
            uvc_host_frame_t *frame = nullptr;
            if (xQueueReceive(_uvc_frames, &frame, pdMS_TO_TICKS(40)) == pdPASS) {
                uvc_host_frame_t *newer = nullptr;
                while (xQueueReceive(_uvc_frames, &newer, 0) == pdPASS) {
                    uvc_host_frame_return(_uvc_stream, frame);
                    frame = newer;
                }
                if (handleUvcFrame(frame) != ESP_OK) {
                    ESP_LOGD(ESP_UTILS_LOG_TAG, "USB camera frame skipped");
                }
                uvc_host_frame_return(_uvc_stream, frame);
            }
            if (shouldExitBySwipe()) {
                swiped = true;
                _preview_running = false;
                break;
            }
        }

        closeUvcStream();
        stopDummyPreview();
        releaseJpegDecoder();
        return swiped;
    }

    void Camera::previewTask()
    {
        bool request_close = false;
        if (usb_uvc_camera_present()) {
            request_close = runUvcPreview();
        }
        if (request_close || !_preview_running) {
            _preview_running = false;
            _preview_task_handle = nullptr;
            if (_close_wait_task) {
                xTaskNotifyGive(_close_wait_task);
            }
            if (request_close) {
                notifyCoreClosed();
            }
            vTaskDelete(NULL);
            return;
        }

        setStatusText("Camera");
        esp_err_t ret = initVideoDriver();
        if (ret == ESP_OK) {
            ret = openVideoDevice();
        }
        if (ret == ESP_OK) {
            ret = setupCameraBuffers();
        }
        if (ret == ESP_OK) {
            ret = startDummyPreview();
        }

        if (ret == ESP_OK) {
            int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            if (ioctl(_video_fd, VIDIOC_STREAMON, &type) != 0) {
                ESP_LOGE(ESP_UTILS_LOG_TAG, "VIDIOC_STREAMON failed");
                ret = ESP_FAIL;
            }
        }

        while (_preview_running && ret == ESP_OK) {
            ret = handleFrame();
            if (shouldExitBySwipe()) {
                request_close = true;
                _preview_running = false;
            }
        }

        if (_video_fd >= 0) {
            int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            ioctl(_video_fd, VIDIOC_STREAMOFF, &type);
        }

        stopDummyPreview();
        releaseCameraBuffers();

        if (_preview_running && ret != ESP_OK) {
            request_close = runUvcPreview();
        }

        _preview_running = false;
        _preview_task_handle = nullptr;

        if (_close_wait_task) {
            xTaskNotifyGive(_close_wait_task);
        }

        if (request_close) {
            notifyCoreClosed();
        }

        vTaskDelete(NULL);
    }

    void Camera::previewTaskEntry(void *arg)
    {
        static_cast<Camera *>(arg)->previewTask();
    }

} // namespace esp_brookesia::apps
