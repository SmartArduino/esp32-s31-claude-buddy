// SPDX-FileCopyrightText: 2026 SmartArduino
// SPDX-License-Identifier: Apache-2.0
// Board constants for the DOIT ESPS31-DevKit (ESP32-S31 + 4.96" ST7102 480x854).
// Timing and pin map adapted from SmartArduino/pxa-workspace,
// firmware/boards/doit-esp32s31-devkit.
#pragma once
#include <stdint.h>

#define DOIT_S31_LCD_WIDTH       480
#define DOIT_S31_LCD_HEIGHT      854

// ~50 Hz ST7102 timing with a long vertical front porch. The ST7102 is a
// TDDI part: its touch controller may only be read while the panel is in VFP.
// 160 MHz / ((2 + 7/9) * 2) = 28.8 MHz.
#define DOIT_S31_LCD_PCLK_HZ     28800000
#define DOIT_S31_LCD_HSYNC       5
#define DOIT_S31_LCD_HBP         40
#define DOIT_S31_LCD_HFP         40
#define DOIT_S31_LCD_VSYNC       5
#define DOIT_S31_LCD_VBP         9
#define DOIT_S31_LCD_LINE_LIMIT  1024
#define DOIT_S31_LCD_VFP         (DOIT_S31_LCD_LINE_LIMIT - DOIT_S31_LCD_HEIGHT - \
                                  DOIT_S31_LCD_VSYNC - DOIT_S31_LCD_VBP)
#define DOIT_S31_LCD_TOTAL_LINES (DOIT_S31_LCD_HEIGHT + DOIT_S31_LCD_VSYNC + \
                                  DOIT_S31_LCD_VBP + DOIT_S31_LCD_VFP)
#define DOIT_S31_LCD_LINE_CLOCKS (DOIT_S31_LCD_WIDTH + DOIT_S31_LCD_HSYNC + \
                                  DOIT_S31_LCD_HBP + DOIT_S31_LCD_HFP)
#define DOIT_S31_LCD_PERIOD_US   ((uint32_t)(((uint64_t)DOIT_S31_LCD_LINE_CLOCKS * \
                                  DOIT_S31_LCD_TOTAL_LINES * 1000000ULL + \
                                  DOIT_S31_LCD_PCLK_HZ / 2) / DOIT_S31_LCD_PCLK_HZ))

// GPIO0/1 are shared by the panel's 9-bit SPI (boot only), the touch I2C,
// the ES8311 control bus and the camera SCCB.
#define DOIT_S31_GPIO_I2C_SDA       0
#define DOIT_S31_GPIO_I2C_SCL       1
#define DOIT_S31_GPIO_SHARED_RESET  9   // LCD + touch reset
#define DOIT_S31_GPIO_BACKLIGHT     37  // LP3321 enable, PWM, active high
#define DOIT_S31_GPIO_TOUCH_INT     38
#define DOIT_S31_GPIO_LCD_SDO       60
#define DOIT_S31_GPIO_LCD_CS_BOOT   61  // LCD chip select shared with the BOOT key
