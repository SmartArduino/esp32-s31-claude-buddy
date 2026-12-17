// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <esp_err.h>
#include <driver/i2c_master.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Start the ST7102 TDDI touch controller (I2C 0x55 on the shared GPIO0/1 bus).
 * Must be called after display_init(): every touch transfer is scheduled into
 * the panel's vertical front porch using the VSYNC clock.
 */
esp_err_t touch_init(void);

/** Attach the touch controller to LVGL as a single pointer device. */
void touch_register_lvgl(lv_display_t *display);

/** The shared I2C0 bus (also wired to the ES8311 codec and camera SCCB). */
i2c_master_bus_handle_t touch_i2c_bus(void);

#ifdef __cplusplus
}
#endif
