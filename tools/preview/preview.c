// SPDX-License-Identifier: Apache-2.0
// PC preview: runs the firmware's own UI code (main/ui) with LVGL on a desktop,
// drives it with a scripted Claude session and dumps every frame, so the
// screenshots and the demo GIF in docs/ come from the real UI, not a mockup.
//
//   preview <frames.raw> <stills.txt>
//
// Frames are raw RGB565 (480x854), one every STEP_MS of virtual time.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "protocol.h"
#include "state.h"
#include "ui.h"

#define W 480
#define H 854
#define STEP_MS 50
#define END_MS 18500

// ---------------------------------------------------------------------------
// virtual clock + ESP-IDF stubs

static int64_t s_now_ms;

int64_t esp_timer_get_time(void) { return s_now_ms * 1000; }

uint32_t esp_random(void)
{
    static uint32_t x = 0x12345678;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static uint32_t tick_cb(void) { return (uint32_t)s_now_ms; }

// ---------------------------------------------------------------------------
// state / protocol stand-ins (single threaded here)

static buddy_state_t s_st = {.version = 1};

void buddy_state_init(void) {}
buddy_state_t *buddy_state_begin(void) { return &s_st; }
void buddy_state_commit(void) { s_st.version++; }
void buddy_state_save_device_name(const char *name) { (void)name; }

bool buddy_state_copy_if_changed(buddy_state_t *out, uint32_t *seen_version)
{
    if (*seen_version == s_st.version) {
        return false;
    }
    *out = s_st;
    *seen_version = s_st.version;
    return true;
}

void buddy_copy_utf8(char *dst, const char *src, size_t n)
{
    strncpy(dst, src, n - 1);
    dst[n - 1] = '\0';
}

esp_err_t protocol_start(void) { return ESP_OK; }
void protocol_post_line(const char *data, size_t len) { (void)data; (void)len; }

static int64_t s_decision_at = -1;
static bool s_decision_approve;
static char s_decision_id[BUDDY_ID_LEN];

void protocol_request_decision(const char *prompt_id, bool approve)
{
    // The real firmware sends {"cmd":"permission",...} over BLE; pretend the
    // notification went out 200 ms later.
    strncpy(s_decision_id, prompt_id, sizeof(s_decision_id) - 1);
    s_decision_approve = approve;
    s_decision_at = s_now_ms + 200;
}

static void deliver_decision(void)
{
    if (s_decision_at < 0 || s_now_ms < s_decision_at) {
        return;
    }
    s_decision_at = -1;
    buddy_state_t *st = buddy_state_begin();
    st->decision_seq++;
    strcpy(st->decided_id, s_decision_id);
    st->decided_approve = s_decision_approve;
    st->decided_sent = true;
    if (s_decision_approve) {
        st->approved++;
    } else {
        st->denied++;
    }
    buddy_state_commit();
}

// ---------------------------------------------------------------------------
// scripted session

static bool s_touch;
static int32_t s_tx, s_ty;

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point.x = s_tx;
    data->point.y = s_ty;
    data->state = s_touch ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static bool at(int64_t ms) { return s_now_ms >= ms && s_now_ms - STEP_MS < ms; }

static void set_entries(buddy_state_t *st, const char *const *e, int n)
{
    st->entry_count = n;
    for (int i = 0; i < n; ++i) {
        strncpy(st->entries[i], e[i], BUDDY_ENTRY_LEN - 1);
    }
}

static void snapshot(int total, int running, int waiting, const char *msg, int64_t tokens)
{
    buddy_state_t *st = buddy_state_begin();
    st->have_snapshot = true;
    st->snapshot_us = esp_timer_get_time();
    st->total = total;
    st->running = running;
    st->waiting = waiting;
    strcpy(st->msg, msg);
    st->tokens = tokens;
    st->tokens_today = tokens / 6;
    buddy_state_commit();
}

static void prompt(const char *id, const char *tool, const char *hint)
{
    buddy_state_t *st = buddy_state_begin();
    st->has_prompt = true;
    strcpy(st->prompt_id, id);
    strcpy(st->prompt_tool, tool);
    strcpy(st->prompt_hint, hint);
    buddy_state_commit();
}

static void clear_prompt(void)
{
    buddy_state_t *st = buddy_state_begin();
    st->has_prompt = false;
    st->prompt_id[0] = '\0';
    buddy_state_commit();
}

static void tap(int64_t start, int32_t x, int32_t y)
{
    if (s_now_ms >= start && s_now_ms < start + 300) {
        s_touch = true;
        s_tx = x;
        s_ty = y;
    } else if (s_now_ms >= start + 300 && s_now_ms < start + 300 + STEP_MS) {
        s_touch = false;
    }
}

static void script(void)
{
    static const char *const work1[] = {
        "10:24  Edit  main/ui/ui.c",
        "10:23  Bash  idf.py build",
        "10:21  Read  main/buddy/protocol.c",
        "10:20  Grep  \"permission\"",
    };
    static const char *const work2[] = {
        "10:25  Bash  git push origin feature/s31",
        "10:24  Edit  main/ui/ui.c",
        "10:23  Bash  idf.py build",
        "10:21  Read  main/buddy/protocol.c",
    };
    static const char *const work3[] = {
        "10:26  \xe6\xb8\x85\xe7\x90\x86\xe6\x9e\x84\xe5\xbb\xba\xe7\x9b\xae\xe5\xbd\x95",  // 清理构建目录
        "10:25  Bash  git push origin feature/s31",
        "10:24  Edit  main/ui/ui.c",
        "10:23  Bash  idf.py build",
    };

    if (at(0)) {
        buddy_state_t *st = buddy_state_begin();
        st->link = BUDDY_LINK_ADVERTISING;
        strcpy(st->ble_name, "Claude-S31-7A3F");
        strcpy(st->device_name, "S31 Buddy");
        buddy_state_commit();
    }
    if (at(2000)) {
        buddy_state_t *st = buddy_state_begin();
        st->link = BUDDY_LINK_CONNECTED;
        st->passkey = 284913;
        st->passkey_visible = true;
        buddy_state_commit();
    }
    if (at(3600)) {
        buddy_state_t *st = buddy_state_begin();
        st->link = BUDDY_LINK_SECURE;
        st->passkey_visible = false;
        strcpy(st->owner, "Maker");
        st->time_valid = true;
        st->epoch_at_sync = 1728008640;  // 10:24 at UTC+8
        st->sync_us = esp_timer_get_time();
        st->tz_offset_s = 8 * 3600;
        set_entries(st, work1, 4);
        strcpy(st->last_turn, "Refactored the status card. Building it now.");
        buddy_state_commit();
        snapshot(3, 2, 0, "Building firmware...", 182400);
    }
    if (at(6400)) {
        buddy_state_t *st = buddy_state_begin();
        set_entries(st, work2, 4);
        buddy_state_commit();
        snapshot(3, 1, 1, "approve: Bash", 183900);
        prompt("req_01", "Bash", "git push origin feature/s31-buddy");
    }
    tap(8600, 252 + 102, 854 - 500 + 360 + 56);  // Approve
    if (at(10400)) {
        clear_prompt();
        snapshot(3, 2, 0, "Pushing branch...", 184600);
    }
    if (at(12000)) {
        buddy_state_t *st = buddy_state_begin();
        set_entries(st, work3, 4);
        strcpy(st->last_turn, "\xe7\xbc\x96\xe8\xaf\x91\xe9\x80\x9a\xe8\xbf\x87\xef\xbc\x8c\xe5\x87\x86\xe5\xa4\x87\xe6\xb8\x85\xe7\x90\x86\xe6\x97\xa7\xe7\x9a\x84\xe6\x9e\x84\xe5\xbb\xba\xe6\x96\x87\xe4\xbb\xb6\xe3\x80\x82");  // 编译通过，准备清理旧的构建文件。
        buddy_state_commit();
        snapshot(3, 1, 1, "approve: Bash", 185200);
        prompt("req_02", "Bash",
               "rm -rf ./build  # \xe5\x88\xa0\xe9\x99\xa4\xe4\xb8\xb4\xe6\x97\xb6\xe6\x9e\x84\xe5\xbb\xba"
               "\xe7\x9b\xae\xe5\xbd\x95\xef\xbc\x8c\xe9\x87\x8d\xe6\x96\xb0\xe7\xbc\x96\xe8\xaf\x91");
        // 删除临时构建目录，重新编译
    }
    tap(14400, 24 + 102, 854 - 500 + 360 + 56);  // Deny
    if (at(16200)) {
        clear_prompt();
        snapshot(3, 0, 0, "Waiting for your next prompt", 185600);
    }
}

// Named stills for the README, taken at these virtual times.
static const struct {
    int64_t ms;
    const char *name;
} k_stills[] = {
    {1500, "onboarding"},
    {3000, "pairing"},
    {5500, "working"},
    {8200, "approval"},
    {9400, "approved"},
    {13900, "approval-cjk"},
    {15000, "denied"},
    {18000, "idle"},
};

// ---------------------------------------------------------------------------

static uint16_t s_fb[W * H];

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
    (void)area;
    (void)px;
    lv_display_flush_ready(disp);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: preview <frames.raw> <stills.txt>\n");
        return 2;
    }
    FILE *frames = fopen(argv[1], "wb");
    FILE *stills = fopen(argv[2], "w");
    if (!frames || !stills) {
        perror("open");
        return 1;
    }

    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *disp = lv_display_create(W, H);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(disp, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(disp, flush_cb);

    lv_indev_t *touch = lv_indev_create();
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, touch_read);
    lv_indev_set_display(touch, disp);

    script();  // t = 0 setup
    ui_init(disp);

    int frame = 0;
    for (s_now_ms = 0; s_now_ms <= END_MS; s_now_ms += STEP_MS, ++frame) {
        if (s_now_ms) {
            script();
        }
        deliver_decision();
        ui_update();
        lv_timer_handler();
        lv_refr_now(disp);
        fwrite(s_fb, sizeof(s_fb), 1, frames);
        for (size_t i = 0; i < sizeof(k_stills) / sizeof(k_stills[0]); ++i) {
            if (at(k_stills[i].ms)) {
                fprintf(stills, "%d %s\n", frame, k_stills[i].name);
            }
        }
    }
    fclose(frames);
    fclose(stills);
    printf("%d frames, %d ms each\n", frame, STEP_MS);
    return 0;
}
