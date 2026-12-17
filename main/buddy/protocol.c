// SPDX-License-Identifier: Apache-2.0
// Parses desktop -> device JSON lines, keeps buddy_state up to date and sends
// acks / permission decisions back over the Nordic UART Service.
#include "protocol.h"
#include "ble_nus.h"
#include "state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <cJSON.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

static const char *TAG = "protocol";

typedef enum {
    ITEM_LINE,
    ITEM_DECISION,
} item_type_t;

typedef struct {
    item_type_t type;
    bool approve;
    char *payload; // JSON line, or prompt id for a decision
} item_t;

static QueueHandle_t s_queue;

static char *dup_bytes(const char *data, size_t len)
{
    char *copy = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!copy) {
        copy = malloc(len + 1);
    }
    if (copy) {
        memcpy(copy, data, len);
        copy[len] = '\0';
    }
    return copy;
}

void protocol_post_line(const char *data, size_t len)
{
    item_t item = {.type = ITEM_LINE, .payload = dup_bytes(data, len)};
    if (!item.payload) {
        return;
    }
    if (xQueueSend(s_queue, &item, 0) != pdTRUE) {
        ESP_LOGW(TAG, "queue full, line dropped");
        free(item.payload);
    }
}

void protocol_request_decision(const char *prompt_id, bool approve)
{
    item_t item = {.type = ITEM_DECISION, .approve = approve,
                   .payload = dup_bytes(prompt_id, strlen(prompt_id))};
    if (item.payload && xQueueSend(s_queue, &item, pdMS_TO_TICKS(100)) != pdTRUE) {
        free(item.payload);
    }
}

// ---------------------------------------------------------------------------
// helpers

static void send_json(cJSON *obj)
{
    char *text = cJSON_PrintUnformatted(obj);
    if (text) {
        if (!ble_nus_send_line(text)) {
            ESP_LOGW(TAG, "not sent (no subscribed link): %.60s", text);
        }
        cJSON_free(text);
    }
    cJSON_Delete(obj);
}

static void send_ack(const char *cmd, bool ok, double n, const char *error)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "ack", cmd);
    cJSON_AddBoolToObject(o, "ok", ok);
    cJSON_AddNumberToObject(o, "n", n);
    if (error) {
        cJSON_AddStringToObject(o, "error", error);
    }
    send_json(o);
}

static int get_int(const cJSON *obj, const char *key, int fallback)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(v) ? (int)v->valuedouble : fallback;
}

static int64_t get_i64(const cJSON *obj, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(v) ? (int64_t)v->valuedouble : 0;
}

static const char *get_str(const cJSON *obj, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

// ---------------------------------------------------------------------------
// desktop -> device

static void handle_snapshot(const cJSON *root)
{
    buddy_state_t *st = buddy_state_begin();
    st->have_snapshot = true;
    st->snapshot_us = esp_timer_get_time();
    st->total = get_int(root, "total", 0);
    st->running = get_int(root, "running", 0);
    st->waiting = get_int(root, "waiting", 0);
    buddy_copy_utf8(st->msg, get_str(root, "msg"), sizeof(st->msg));
    st->tokens = get_i64(root, "tokens");
    st->tokens_today = get_i64(root, "tokens_today");

    st->entry_count = 0;
    const cJSON *entries = cJSON_GetObjectItemCaseSensitive(root, "entries");
    const cJSON *entry;
    cJSON_ArrayForEach(entry, entries) {
        if (st->entry_count >= BUDDY_MAX_ENTRIES) {
            break;
        }
        if (cJSON_IsString(entry)) {
            buddy_copy_utf8(st->entries[st->entry_count++], entry->valuestring, BUDDY_ENTRY_LEN);
        }
    }

    const cJSON *prompt = cJSON_GetObjectItemCaseSensitive(root, "prompt");
    const char *id = cJSON_IsObject(prompt) ? get_str(prompt, "id") : NULL;
    if (id && id[0]) {
        st->has_prompt = true;
        buddy_copy_utf8(st->prompt_id, id, sizeof(st->prompt_id));
        buddy_copy_utf8(st->prompt_tool, get_str(prompt, "tool"), sizeof(st->prompt_tool));
        // Keep the hint's line breaks readable: they are flattened to spaces.
        buddy_copy_utf8(st->prompt_hint, get_str(prompt, "hint"), sizeof(st->prompt_hint));
    } else {
        st->has_prompt = false;
    }
    buddy_state_commit();
}

static void handle_turn(const cJSON *root)
{
    const cJSON *content = cJSON_GetObjectItemCaseSensitive(root, "content");
    const char *text = NULL;
    const char *tool = NULL;
    const cJSON *block;
    cJSON_ArrayForEach(block, content) {
        const char *type = get_str(block, "type");
        if (!type) {
            continue;
        }
        if (!text && strcmp(type, "text") == 0) {
            const char *t = get_str(block, "text");
            if (t && t[0]) {
                text = t;
            }
        } else if (!tool && strcmp(type, "tool_use") == 0) {
            tool = get_str(block, "name");
        }
    }
    if (!text && !tool) {
        return;
    }
    buddy_state_t *st = buddy_state_begin();
    if (text) {
        buddy_copy_utf8(st->last_turn, text, sizeof(st->last_turn));
    } else {
        char tmp[BUDDY_TURN_LEN];
        snprintf(tmp, sizeof(tmp), "Using tool: %s", tool);
        buddy_copy_utf8(st->last_turn, tmp, sizeof(st->last_turn));
    }
    ++st->turn_seq;
    buddy_state_commit();
}

static void handle_time(const cJSON *arr)
{
    const cJSON *epoch = cJSON_GetArrayItem(arr, 0);
    const cJSON *offset = cJSON_GetArrayItem(arr, 1);
    if (!cJSON_IsNumber(epoch)) {
        return;
    }
    const struct timeval tv = {.tv_sec = (time_t)epoch->valuedouble};
    settimeofday(&tv, NULL);
    buddy_state_t *st = buddy_state_begin();
    st->time_valid = true;
    st->epoch_at_sync = (int64_t)epoch->valuedouble;
    st->sync_us = esp_timer_get_time();
    st->tz_offset_s = cJSON_IsNumber(offset) ? (int32_t)offset->valuedouble : 0;
    buddy_state_commit();
}

static void send_status(void)
{
    buddy_state_t snapshot;
    uint32_t seen = 0;
    buddy_state_copy_if_changed(&snapshot, &seen);

    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "ack", "status");
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON *data = cJSON_AddObjectToObject(o, "data");
    cJSON_AddStringToObject(data, "name", snapshot.device_name);
    cJSON_AddBoolToObject(data, "sec", ble_nus_is_secure());
    cJSON *sys = cJSON_AddObjectToObject(data, "sys");
    cJSON_AddNumberToObject(sys, "up", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(sys, "heap", (double)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON *stats = cJSON_AddObjectToObject(data, "stats");
    cJSON_AddNumberToObject(stats, "appr", snapshot.approved);
    cJSON_AddNumberToObject(stats, "deny", snapshot.denied);
    send_json(o);
}

static void handle_cmd(const cJSON *root, const char *cmd)
{
    if (strcmp(cmd, "status") == 0) {
        send_status();
    } else if (strcmp(cmd, "name") == 0 || strcmp(cmd, "owner") == 0) {
        const char *name = get_str(root, "name");
        if (!name) {
            send_ack(cmd, false, 0, "missing name");
            return;
        }
        const bool is_owner = cmd[0] == 'o';
        buddy_state_t *st = buddy_state_begin();
        char *dst = is_owner ? st->owner : st->device_name;
        buddy_copy_utf8(dst, name, BUDDY_NAME_LEN);
        char saved[BUDDY_NAME_LEN];
        strlcpy(saved, st->device_name, sizeof(saved));
        buddy_state_commit();
        if (!is_owner) {
            buddy_state_save_device_name(saved);
        }
        send_ack(cmd, true, 0, NULL);
    } else if (strcmp(cmd, "unpair") == 0) {
        send_ack(cmd, true, 0, NULL);
        vTaskDelay(pdMS_TO_TICKS(100));
        ble_nus_unpair_all();
    } else if (strcmp(cmd, "char_begin") == 0 || strcmp(cmd, "file") == 0 ||
               strcmp(cmd, "chunk") == 0 || strcmp(cmd, "file_end") == 0 ||
               strcmp(cmd, "char_end") == 0) {
        send_ack(cmd, false, 0, "folder push not supported yet");
    } else {
        ESP_LOGW(TAG, "unknown cmd '%s'", cmd);
        send_ack(cmd, false, 0, "unknown command");
    }
}

static void handle_line(const char *line)
{
    cJSON *root = cJSON_Parse(line);
    if (!cJSON_IsObject(root)) {
        ESP_LOGW(TAG, "bad JSON: %.80s", line);
        cJSON_Delete(root);
        return;
    }
    const char *cmd = get_str(root, "cmd");
    const char *evt = get_str(root, "evt");
    const cJSON *time_arr = cJSON_GetObjectItemCaseSensitive(root, "time");
    if (cmd) {
        ESP_LOGI(TAG, "cmd %s", cmd);
        handle_cmd(root, cmd);
    } else if (evt) {
        if (strcmp(evt, "turn") == 0) {
            handle_turn(root);
        }
    } else if (cJSON_IsArray(time_arr)) {
        handle_time(time_arr);
    } else if (cJSON_GetObjectItemCaseSensitive(root, "total") ||
               cJSON_GetObjectItemCaseSensitive(root, "running") ||
               cJSON_GetObjectItemCaseSensitive(root, "prompt") ||
               cJSON_GetObjectItemCaseSensitive(root, "msg")) {
        handle_snapshot(root);
    } else {
        ESP_LOGW(TAG, "unhandled: %.80s", line);
    }
    cJSON_Delete(root);
}

// ---------------------------------------------------------------------------
// device -> desktop

static void handle_decision(const char *id, bool approve)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "cmd", "permission");
    cJSON_AddStringToObject(o, "id", id);
    cJSON_AddStringToObject(o, "decision", approve ? "once" : "deny");
    char *text = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    const bool sent = text && ble_nus_send_line(text);
    cJSON_free(text);
    ESP_LOGI(TAG, "decision %s for %s: %s", approve ? "once" : "deny", id, sent ? "sent" : "NOT sent");

    buddy_state_t *st = buddy_state_begin();
    buddy_copy_utf8(st->decided_id, id, sizeof(st->decided_id));
    st->decided_approve = approve;
    st->decided_sent = sent;
    ++st->decision_seq;
    if (sent) {
        if (approve) {
            ++st->approved;
        } else {
            ++st->denied;
        }
    }
    buddy_state_commit();
}

static void protocol_task(void *arg)
{
    item_t item;
    for (;;) {
        if (xQueueReceive(s_queue, &item, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (item.type == ITEM_LINE) {
            handle_line(item.payload);
        } else {
            handle_decision(item.payload, item.approve);
        }
        free(item.payload);
    }
}

esp_err_t protocol_start(void)
{
    s_queue = xQueueCreate(16, sizeof(item_t));
    if (!s_queue) {
        return ESP_ERR_NO_MEM;
    }
    return xTaskCreatePinnedToCore(protocol_task, "protocol", 6144, NULL, 5, NULL, 0) == pdPASS
           ? ESP_OK : ESP_ERR_NO_MEM;
}
