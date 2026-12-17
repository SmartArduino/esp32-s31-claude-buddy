// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Build the whole screen. Call once, from the task that runs LVGL. */
void ui_init(lv_display_t *display);

/** Apply state changes and time-based updates. Call from the LVGL task. */
void ui_update(void);

#ifdef __cplusplus
}
#endif
