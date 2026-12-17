// SPDX-License-Identifier: Apache-2.0
#include "state.h"

#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <nvs.h>

static buddy_state_t s_state;
static SemaphoreHandle_t s_mutex;
static StaticSemaphore_t s_mutex_storage;

void buddy_copy_utf8(char *dst, const char *src, size_t n)
{
    if (!n) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strnlen(src, n - 1);
    if (src[len] != '\0') {
        // Truncated: back off to the start of a UTF-8 sequence.
        while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) {
            --len;
        }
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
    // Flatten control characters so a label stays on its line.
    for (size_t i = 0; i < len; ++i) {
        if ((unsigned char)dst[i] < 0x20) {
            dst[i] = ' ';
        }
    }
}

void buddy_state_init(void)
{
    s_mutex = xSemaphoreCreateMutexStatic(&s_mutex_storage);
    memset(&s_state, 0, sizeof(s_state));
    strcpy(s_state.device_name, "S31 Buddy");
    nvs_handle_t nvs;
    if (nvs_open("buddy", NVS_READONLY, &nvs) == ESP_OK) {
        size_t len = sizeof(s_state.device_name);
        if (nvs_get_str(nvs, "name", s_state.device_name, &len) != ESP_OK) {
            strcpy(s_state.device_name, "S31 Buddy");
        }
        nvs_close(nvs);
    }
    s_state.version = 1;
}

buddy_state_t *buddy_state_begin(void)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    return &s_state;
}

void buddy_state_commit(void)
{
    ++s_state.version;
    xSemaphoreGive(s_mutex);
}

bool buddy_state_copy_if_changed(buddy_state_t *out, uint32_t *seen_version)
{
    bool changed = false;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (s_state.version != *seen_version) {
        memcpy(out, &s_state, sizeof(s_state));
        *seen_version = s_state.version;
        changed = true;
    }
    xSemaphoreGive(s_mutex);
    return changed;
}

void buddy_state_save_device_name(const char *name)
{
    nvs_handle_t nvs;
    if (nvs_open("buddy", NVS_READWRITE, &nvs) == ESP_OK) {
        nvs_set_str(nvs, "name", name);
        nvs_commit(nvs);
        nvs_close(nvs);
    }
}
