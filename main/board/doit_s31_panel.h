// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <esp_lcd_panel_ops.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Initialise the ST7102 over its 9-bit SPI (bit-banged on the shared GPIO0/1)
 * and create the RGB565 -> RGB888 parallel panel with two PSRAM frame buffers.
 * GPIO0/1 are released afterwards so the I2C driver can take them.
 */
esp_err_t doit_s31_panel_create(esp_lcd_panel_handle_t *panel);

#ifdef __cplusplus
}
#endif
