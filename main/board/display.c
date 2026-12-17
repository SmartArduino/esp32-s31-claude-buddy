// SPDX-License-Identifier: Apache-2.0
// RGB scan-out + LVGL glue for the DOIT ESPS31-DevKit.
#include "display.h"
#include "doit_s31_config.h"
#include "doit_s31_panel.h"

#include <driver/ledc.h>
#include <esp_attr.h>
#include <esp_check.h>
#include <esp_lcd_panel_rgb.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

static const char *TAG = "display";

static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_fb_done;
static StaticSemaphore_t s_fb_done_storage;

static portMUX_TYPE s_scan_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_scan_frame;
static uint32_t s_scan_ts;
static uint32_t s_scan_period;

static bool IRAM_ATTR on_vsync(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t *edata, void *ctx)
{
    const uint32_t now = (uint32_t)esp_timer_get_time();
    portENTER_CRITICAL_ISR(&s_scan_lock);
    if (s_scan_ts) {
        s_scan_period = now - s_scan_ts;
    }
    s_scan_ts = now;
    ++s_scan_frame;
    portEXIT_CRITICAL_ISR(&s_scan_lock);
    return false;
}

static bool IRAM_ATTR on_frame_buf_complete(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t *edata, void *ctx)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_fb_done, &woken);
    return woken == pdTRUE;
}

void display_scan_latest(display_scan_t *out)
{
    portENTER_CRITICAL(&s_scan_lock);
    out->frame = s_scan_frame;
    out->timestamp_us = s_scan_ts;
    out->period_us = s_scan_period;
    portEXIT_CRITICAL(&s_scan_lock);
}

void display_backlight_set(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    const uint32_t duty = (1023u * percent) / 100u;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

static esp_err_t backlight_init(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 20000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    const ledc_channel_config_t channel = {
        .gpio_num = DOIT_S31_GPIO_BACKLIGHT,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "backlight timer");
    return ledc_channel_config(&channel);
}

// LVGL direct mode: LVGL draws dirty areas straight into the frame buffer that
// is not being scanned, then we flip. LVGL copies the dirty areas into the
// other buffer before the next frame, so both stay in sync.
static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    if (lv_display_flush_is_last(disp)) {
        (void)xSemaphoreTake(s_fb_done, 0);
        ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(s_panel, 0, 0, DOIT_S31_LCD_WIDTH, DOIT_S31_LCD_HEIGHT, px_map));
        // Wait until the DMA has switched to the new buffer: the old one is
        // where LVGL draws next.
        if (xSemaphoreTake(s_fb_done, pdMS_TO_TICKS(200)) != pdTRUE) {
            ESP_LOGW(TAG, "frame buffer switch timed out");
        }
    }
    lv_display_flush_ready(disp);
}

static uint32_t tick_cb(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

esp_err_t display_init(lv_display_t **out_display)
{
    s_fb_done = xSemaphoreCreateBinaryStatic(&s_fb_done_storage);
    ESP_RETURN_ON_ERROR(backlight_init(), TAG, "backlight");
    ESP_RETURN_ON_ERROR(doit_s31_panel_create(&s_panel), TAG, "panel");

    void *fb0 = NULL, *fb1 = NULL;
    ESP_RETURN_ON_ERROR(esp_lcd_rgb_panel_get_frame_buffer(s_panel, 2, &fb0, &fb1), TAG, "frame buffers");

    const esp_lcd_rgb_panel_event_callbacks_t callbacks = {
        .on_vsync = on_vsync,
        .on_frame_buf_complete = on_frame_buf_complete,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_rgb_panel_register_event_callbacks(s_panel, &callbacks, NULL), TAG, "callbacks");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "panel init");

    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *disp = lv_display_create(DOIT_S31_LCD_WIDTH, DOIT_S31_LCD_HEIGHT);
    ESP_RETURN_ON_FALSE(disp, ESP_ERR_NO_MEM, TAG, "lv_display_create");
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    // Start drawing into buffer 1; buffer 0 is the one being scanned out.
    lv_display_set_buffers(disp, fb1, fb0, DOIT_S31_LCD_WIDTH * DOIT_S31_LCD_HEIGHT * 2,
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(disp, flush_cb);

    ESP_LOGI(TAG, "ST7102 %dx%d, PCLK %d Hz, frame %lu us (VFP %d lines)",
             DOIT_S31_LCD_WIDTH, DOIT_S31_LCD_HEIGHT, DOIT_S31_LCD_PCLK_HZ,
             (unsigned long)DOIT_S31_LCD_PERIOD_US, DOIT_S31_LCD_VFP);
    *out_display = disp;
    return ESP_OK;
}

void display_show_first_frame(lv_display_t *display)
{
    lv_obj_invalidate(lv_display_get_screen_active(display));
    lv_refr_now(display);
    // Let the TDDI settle on a fully scanned frame before lighting it up.
    vTaskDelay(pdMS_TO_TICKS(100));
    display_backlight_set(CONFIG_BUDDY_BACKLIGHT_PERCENT);
}
