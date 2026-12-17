// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include <esp_err.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t frame;        // VSYNC counter
    uint32_t timestamp_us; // low 32 bits of esp_timer at the latest VSYNC
    uint32_t period_us;    // interval between the two latest VSYNCs
} display_scan_t;

/** Bring up the ST7102 panel and an LVGL display that renders straight into
 *  the two RGB frame buffers (LVGL direct mode, tear-free buffer flips). */
esp_err_t display_init(lv_display_t **out_display);

/** Render the current screen once and switch the backlight on. */
void display_show_first_frame(lv_display_t *display);

/** Latest VSYNC timing; used to place touch reads inside the panel's VFP. */
void display_scan_latest(display_scan_t *out);

void display_backlight_set(uint8_t percent);

#ifdef __cplusplus
}
#endif
