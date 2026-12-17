// SPDX-License-Identifier: Apache-2.0
// S31 Buddy: a desk companion for Claude Code / Claude Cowork on the
// DOIT ESPS31-DevKit (ESP32-S31, 4.96" 480x854 touch LCD).
//
// It speaks the Hardware Buddy BLE protocol of the Claude desktop apps:
// shows sessions and recent activity, and lets you approve or deny tool
// permission prompts from the touch screen.
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>

#include "ble_nus.h"
#include "display.h"
#include "protocol.h"
#include "state.h"
#include "touch.h"
#include "ui.h"

static const char *TAG = "main";

static void ui_task(void *arg)
{
    for (;;) {
        ui_update();
        uint32_t wait_ms = lv_timer_handler();
        if (wait_ms > 20) {
            wait_ms = 20;
        } else if (wait_ms < 2) {
            wait_ms = 2;
        }
        vTaskDelay(pdMS_TO_TICKS(wait_ms));
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    buddy_state_init();

    lv_display_t *display = NULL;
    ESP_ERROR_CHECK(display_init(&display));
    ui_init(display);
    display_show_first_frame(display);

    // Touch needs a running RGB scan: reads are placed in the panel's VFP.
    err = touch_init();
    if (err == ESP_OK) {
        touch_register_lvgl(display);
    } else {
        ESP_LOGW(TAG, "touch unavailable (%s); the UI still runs", esp_err_to_name(err));
    }

    ESP_ERROR_CHECK(protocol_start());
    ESP_ERROR_CHECK(ble_nus_init());

    // All LVGL calls happen in this task from here on.
    xTaskCreatePinnedToCore(ui_task, "ui", 16384, NULL, 4, NULL, 1);
    ESP_LOGI(TAG, "S31 Buddy running");
}
