// SPDX-License-Identifier: Apache-2.0
// 480x854 portrait UI: header, mascot, session stats, recent activity and a
// slide-up permission card with big Approve / Deny buttons.
// UI strings stay ASCII (Montserrat); desktop text falls back to a GB2312 Noto Sans SC font
// so Chinese prompts and transcript lines render too.
#include "ui.h"
#include "mascot.h"
#include "protocol.h"
#include "state.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <esp_timer.h>

#define SCR_W 480
#define SCR_H 854

#define COL_BG       0x141413
#define COL_PANEL    0x1F1E1C
#define COL_PANEL2   0x2A2926
#define COL_CODE     0x0E0E0D
#define COL_TEXT     0xF0EEE6
#define COL_MUTED    0x9C9A92
#define COL_ACCENT   0xD97757
#define COL_OK       0x8BC48A
#define COL_WARN     0xE8B04B
#define COL_DANGER   0xE5604D

#define CARD_H       520
#define CARD_Y_SHOWN (SCR_H - 500)
#define HEARTBEAT_STALE_US (30LL * 1000000)
#define REACTION_MS  2500

LV_FONT_DECLARE(font_noto_sc_16);  // GB2312 + CJK punctuation, main/fonts

static lv_font_t s_font16;   // Montserrat 16 + CJK fallback
static lv_font_t s_font20;   // Montserrat 20 + CJK fallback
static lv_font_t s_font24;   // Montserrat 24 + CJK fallback (device name)

static buddy_state_t s_st;
static uint32_t s_seen_version;
static uint32_t s_seen_decision;

// header
static lv_obj_t *s_title, *s_link_pill, *s_link_label, *s_greeting, *s_clock;
// mascot area
static lv_obj_t *s_mood_label, *s_msg_label;
// stats
static lv_obj_t *s_stat_value[3], *s_stat_card[3], *s_tokens;
// activity
static lv_obj_t *s_entries[BUDDY_MAX_ENTRIES], *s_onboard, *s_turn;
// footer
static lv_obj_t *s_footer_name, *s_footer_counts;
// permission card
static lv_obj_t *s_card, *s_card_tool, *s_card_hint, *s_card_timer, *s_card_status;
static lv_obj_t *s_btn_deny, *s_btn_approve;
static bool s_card_visible;
static bool s_decided;
static char s_card_id[BUDDY_ID_LEN];
static int64_t s_card_since_us;
// pairing overlay
static lv_obj_t *s_pair, *s_pair_code;

static mascot_mood_t s_reaction_mood;
static int64_t s_reaction_until_us;
static int64_t s_last_tick_us;

// ---------------------------------------------------------------------------
// helpers

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text);
    return l;
}

static lv_obj_t *panel(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, int32_t radius)
{
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_remove_style_all(p);
    lv_obj_set_pos(p, x, y);
    lv_obj_set_size(p, w, h);
    lv_obj_set_style_bg_color(p, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(p, radius, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

static void fmt_count(char *buf, size_t n, int64_t v)
{
    if (v < 1000) {
        snprintf(buf, n, "%lld", (long long)v);
    } else if (v < 1000000) {
        snprintf(buf, n, "%.1fk", (double)v / 1000.0);
    } else {
        snprintf(buf, n, "%.1fM", (double)v / 1000000.0);
    }
}

static void set_text_if_changed(lv_obj_t *l, const char *text)
{
    const char *cur = lv_label_get_text(l);
    if (!cur || strcmp(cur, text) != 0) {
        lv_label_set_text(l, text);
    }
}

static void set_hidden(lv_obj_t *o, bool hidden)
{
    if (hidden) {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

// ---------------------------------------------------------------------------
// permission card

static void card_y_cb(void *var, int32_t v) { lv_obj_set_y(var, v); }

static void card_hidden_cb(lv_anim_t *a)
{
    lv_obj_add_flag(s_card, LV_OBJ_FLAG_HIDDEN);
}

static void card_slide(bool show)
{
    lv_anim_delete(s_card, card_y_cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_card);
    lv_anim_set_exec_cb(&a, card_y_cb);
    lv_anim_set_values(&a, lv_obj_get_y(s_card), show ? CARD_Y_SHOWN : SCR_H);
    lv_anim_set_duration(&a, show ? 320 : 260);
    lv_anim_set_path_cb(&a, show ? lv_anim_path_ease_out : lv_anim_path_ease_in);
    if (!show) {
        lv_anim_set_completed_cb(&a, card_hidden_cb);
    } else {
        lv_obj_remove_flag(s_card, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_card);
        lv_obj_move_foreground(s_pair);
    }
    lv_anim_start(&a);
    s_card_visible = show;
}

static void set_buttons_enabled(bool enabled)
{
    if (enabled) {
        lv_obj_remove_state(s_btn_deny, LV_STATE_DISABLED);
        lv_obj_remove_state(s_btn_approve, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(s_btn_deny, LV_STATE_DISABLED);
        lv_obj_add_state(s_btn_approve, LV_STATE_DISABLED);
    }
}

static void decide(bool approve)
{
    if (!s_card_visible || s_decided || !s_card_id[0]) {
        return;
    }
    s_decided = true;
    set_buttons_enabled(false);
    lv_label_set_text(s_card_status, approve ? "Approving..." : "Denying...");
    lv_obj_set_style_text_color(s_card_status, lv_color_hex(COL_MUTED), 0);
    s_reaction_mood = approve ? MASCOT_HAPPY : MASCOT_SAD;
    s_reaction_until_us = esp_timer_get_time() + REACTION_MS * 1000LL;
    protocol_request_decision(s_card_id, approve);
}

static void approve_cb(lv_event_t *e) { decide(true); }
static void deny_cb(lv_event_t *e) { decide(false); }

static lv_obj_t *big_button(lv_obj_t *parent, int32_t x, const char *text, uint32_t bg, uint32_t fg,
                            uint32_t border, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_pos(b, x, 360);
    lv_obj_set_size(b, 204, 112);
    lv_obj_set_style_radius(b, 24, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(border), 0);
    lv_obj_set_style_border_width(b, 3, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_STATE_PRESSED);
    lv_obj_set_style_transform_scale(b, 236, LV_STATE_PRESSED);
    lv_obj_set_style_transform_pivot_x(b, 102, 0);
    lv_obj_set_style_transform_pivot_y(b, 56, 0);
    lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = label(b, &lv_font_montserrat_28, fg, text);
    lv_obj_center(l);
    return b;
}

static void build_card(lv_obj_t *scr)
{
    s_card = panel(scr, 0, SCR_H, SCR_W, CARD_H, COL_PANEL, 32);
    lv_obj_set_style_border_side(s_card, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(s_card, 4, 0);
    lv_obj_set_style_border_color(s_card, lv_color_hex(COL_ACCENT), 0);
    lv_obj_add_flag(s_card, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *cap = label(s_card, &lv_font_montserrat_14, COL_ACCENT, "PERMISSION REQUEST");
    lv_obj_set_style_text_letter_space(cap, 2, 0);
    lv_obj_set_pos(cap, 28, 28);

    s_card_timer = label(s_card, &lv_font_montserrat_16, COL_MUTED, "0:00");
    lv_obj_align(s_card_timer, LV_ALIGN_TOP_RIGHT, -28, 26);

    s_card_tool = label(s_card, &lv_font_montserrat_40, COL_TEXT, "");
    lv_obj_set_pos(s_card_tool, 26, 52);
    lv_obj_set_width(s_card_tool, SCR_W - 52);
    lv_label_set_long_mode(s_card_tool, LV_LABEL_LONG_MODE_DOTS);

    lv_obj_t *code = panel(s_card, 24, 112, SCR_W - 48, 200, COL_CODE, 16);
    lv_obj_set_style_pad_all(code, 16, 0);
    lv_obj_add_flag(code, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(code, LV_DIR_VER);
    s_card_hint = label(code, &s_font20, COL_TEXT, "");
    lv_obj_set_width(s_card_hint, lv_pct(100));
    lv_label_set_long_mode(s_card_hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_line_space(s_card_hint, 4, 0);

    s_card_status = label(s_card, &lv_font_montserrat_16, COL_MUTED, "");
    lv_obj_set_pos(s_card_status, 28, 326);
    lv_obj_set_width(s_card_status, SCR_W - 56);
    lv_label_set_long_mode(s_card_status, LV_LABEL_LONG_MODE_DOTS);

    s_btn_deny = big_button(s_card, 24, LV_SYMBOL_CLOSE "  Deny", COL_PANEL2, COL_TEXT, COL_DANGER, deny_cb);
    s_btn_approve = big_button(s_card, SCR_W - 24 - 204, LV_SYMBOL_OK "  Approve", COL_ACCENT, 0x1A1410,
                               COL_ACCENT, approve_cb);
}

static void show_prompt(const buddy_state_t *st)
{
    strlcpy(s_card_id, st->prompt_id, sizeof(s_card_id));
    s_decided = false;
    s_card_since_us = esp_timer_get_time();
    lv_label_set_text(s_card_tool, st->prompt_tool[0] ? st->prompt_tool : "Tool");
    lv_label_set_text(s_card_hint, st->prompt_hint[0] ? st->prompt_hint : "(no details)");
    lv_obj_scroll_to_y(lv_obj_get_parent(s_card_hint), 0, LV_ANIM_OFF);
    lv_label_set_text(s_card_status, "Allow this once, or deny it.");
    lv_obj_set_style_text_color(s_card_status, lv_color_hex(COL_MUTED), 0);
    lv_label_set_text(s_card_timer, "0:00");
    set_buttons_enabled(true);
    if (!s_card_visible) {
        card_slide(true);
    }
}

// ---------------------------------------------------------------------------
// pairing overlay

static void build_pairing(lv_obj_t *scr)
{
    s_pair = panel(scr, 0, 0, SCR_W, SCR_H, COL_BG, 0);
    lv_obj_set_style_bg_opa(s_pair, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_pair, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *icon = label(s_pair, &lv_font_montserrat_48, COL_ACCENT, LV_SYMBOL_BLUETOOTH);
    lv_obj_align(icon, LV_ALIGN_CENTER, 0, -170);
    lv_obj_t *title = label(s_pair, &lv_font_montserrat_28, COL_TEXT, "Pairing request");
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -100);
    lv_obj_t *hint = label(s_pair, &lv_font_montserrat_16, COL_MUTED, "Type this code on your computer");
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, -60);

    lv_obj_t *box = panel(s_pair, 0, 0, 400, 130, COL_PANEL, 24);
    lv_obj_set_style_border_color(box, lv_color_hex(COL_ACCENT), 0);
    lv_obj_set_style_border_width(box, 3, 0);
    lv_obj_align(box, LV_ALIGN_CENTER, 0, 40);
    s_pair_code = label(box, &lv_font_montserrat_48, COL_TEXT, "000 000");
    lv_obj_set_style_text_letter_space(s_pair_code, 6, 0);
    lv_obj_center(s_pair_code);

    lv_obj_t *foot = label(s_pair, &lv_font_montserrat_14, COL_MUTED,
                           "LE Secure Connections - the link is encrypted after this");
    lv_obj_align(foot, LV_ALIGN_CENTER, 0, 140);
}

// ---------------------------------------------------------------------------
// build

void ui_init(lv_display_t *display)
{
    s_font16 = lv_font_montserrat_16;
    s_font16.fallback = &font_noto_sc_16;
    s_font20 = lv_font_montserrat_20;
    s_font20.fallback = &font_noto_sc_16;
    s_font24 = lv_font_montserrat_24;
    s_font24.fallback = &font_noto_sc_16;

    lv_obj_t *scr = lv_display_get_screen_active(display);
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    // Header
    s_title = label(scr, &s_font24, COL_TEXT, "S31 Buddy");
    lv_obj_set_pos(s_title, 24, 18);
    s_greeting = label(scr, &s_font16, COL_MUTED, "");
    lv_obj_set_pos(s_greeting, 24, 52);

    s_link_pill = panel(scr, 0, 0, LV_SIZE_CONTENT, LV_SIZE_CONTENT, COL_PANEL2, LV_RADIUS_CIRCLE);
    lv_obj_set_style_pad_hor(s_link_pill, 14, 0);
    lv_obj_set_style_pad_ver(s_link_pill, 6, 0);
    lv_obj_align(s_link_pill, LV_ALIGN_TOP_RIGHT, -20, 18);
    s_link_label = label(s_link_pill, &lv_font_montserrat_14, COL_MUTED, LV_SYMBOL_BLUETOOTH " Starting");
    s_clock = label(scr, &lv_font_montserrat_16, COL_MUTED, "");
    lv_obj_align(s_clock, LV_ALIGN_TOP_RIGHT, -24, 54);

    // Mascot + mood
    lv_obj_t *m = mascot_create(scr);
    lv_obj_align(m, LV_ALIGN_TOP_MID, 0, 78);
    s_mood_label = label(scr, &lv_font_montserrat_28, COL_TEXT, "");
    lv_obj_align(s_mood_label, LV_ALIGN_TOP_MID, 0, 370);
    s_msg_label = label(scr, &s_font16, COL_MUTED, "");
    lv_obj_set_width(s_msg_label, SCR_W - 48);
    lv_obj_set_style_text_align(s_msg_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_msg_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(s_msg_label, LV_ALIGN_TOP_MID, 0, 408);

    // Stats
    static const char *captions[3] = {"SESSIONS", "RUNNING", "WAITING"};
    for (int i = 0; i < 3; ++i) {
        s_stat_card[i] = panel(scr, 24 + i * 148, 440, 136, 96, COL_PANEL, 18);
        lv_obj_set_style_border_color(s_stat_card[i], lv_color_hex(COL_ACCENT), 0);
        lv_obj_set_style_border_width(s_stat_card[i], 0, 0);
        s_stat_value[i] = label(s_stat_card[i], &lv_font_montserrat_40, COL_TEXT, "-");
        lv_obj_align(s_stat_value[i], LV_ALIGN_TOP_MID, 0, 8);
        lv_obj_t *cap = label(s_stat_card[i], &lv_font_montserrat_14, COL_MUTED, captions[i]);
        lv_obj_set_style_text_letter_space(cap, 1, 0);
        lv_obj_align(cap, LV_ALIGN_BOTTOM_MID, 0, -10);
    }
    s_tokens = label(scr, &lv_font_montserrat_16, COL_MUTED, "");
    lv_obj_align(s_tokens, LV_ALIGN_TOP_MID, 0, 548);

    // Activity
    lv_obj_t *act = panel(scr, 24, 580, SCR_W - 48, 226, COL_PANEL, 18);
    lv_obj_set_style_pad_all(act, 16, 0);
    lv_obj_t *act_cap = label(act, &lv_font_montserrat_14, COL_MUTED, "RECENT ACTIVITY");
    lv_obj_set_style_text_letter_space(act_cap, 1, 0);
    lv_obj_set_pos(act_cap, 0, 0);
    for (int i = 0; i < BUDDY_MAX_ENTRIES; ++i) {
        s_entries[i] = label(act, &s_font16, i == 0 ? COL_TEXT : COL_MUTED, "");
        lv_obj_set_width(s_entries[i], SCR_W - 80);
        lv_label_set_long_mode(s_entries[i], LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_pos(s_entries[i], 0, 26 + i * 22);
    }
    s_turn = label(act, &s_font16, COL_ACCENT, "");
    lv_obj_set_width(s_turn, SCR_W - 80);
    lv_obj_set_height(s_turn, 40);
    lv_label_set_long_mode(s_turn, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(s_turn, 0, 158);
    s_onboard = label(act, &lv_font_montserrat_16, COL_TEXT, "");
    lv_obj_set_width(s_onboard, SCR_W - 80);
    lv_label_set_long_mode(s_onboard, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_line_space(s_onboard, 6, 0);
    lv_obj_set_pos(s_onboard, 0, 28);

    // Footer
    s_footer_name = label(scr, &lv_font_montserrat_14, COL_MUTED, "");
    lv_obj_set_pos(s_footer_name, 24, 822);
    s_footer_counts = label(scr, &lv_font_montserrat_14, COL_MUTED, "");
    lv_obj_align(s_footer_counts, LV_ALIGN_TOP_RIGHT, -24, 822);

    build_card(scr);
    build_pairing(scr);
    ui_update();
}

// ---------------------------------------------------------------------------
// update

static bool link_up(const buddy_state_t *st)
{
    return st->link == BUDDY_LINK_CONNECTED || st->link == BUDDY_LINK_SECURE;
}

static void update_header(const buddy_state_t *st)
{
    const char *text = LV_SYMBOL_BLUETOOTH " Starting";
    uint32_t color = COL_MUTED;
    switch (st->link) {
    case BUDDY_LINK_STARTING:
        break;
    case BUDDY_LINK_ADVERTISING:
        text = LV_SYMBOL_BLUETOOTH " Ready to pair";
        break;
    case BUDDY_LINK_CONNECTED:
        text = LV_SYMBOL_BLUETOOTH " Connected";
        color = COL_WARN;
        break;
    case BUDDY_LINK_SECURE:
        text = LV_SYMBOL_BLUETOOTH " Linked + encrypted";
        color = COL_OK;
        break;
    }
    set_text_if_changed(s_link_label, text);
    lv_obj_set_style_text_color(s_link_label, lv_color_hex(color), 0);

    char buf[64];
    if (st->owner[0]) {
        snprintf(buf, sizeof(buf), "Hi, %s", st->owner);
    } else {
        strlcpy(buf, "Your Claude Code desk buddy", sizeof(buf));
    }
    set_text_if_changed(s_greeting, buf);
    set_text_if_changed(s_title, st->device_name[0] ? st->device_name : "S31 Buddy");
}

static void update_clock(const buddy_state_t *st, int64_t now_us)
{
    char buf[16] = "";
    if (st->time_valid) {
        const time_t local = (time_t)(st->epoch_at_sync + (now_us - st->sync_us) / 1000000 + st->tz_offset_s);
        struct tm tm;
        gmtime_r(&local, &tm);
        snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    }
    set_text_if_changed(s_clock, buf);
}

static void update_body(const buddy_state_t *st)
{
    char buf[96];
    const bool linked = link_up(st);
    const bool data = linked && st->have_snapshot;

    // stats
    const int values[3] = {st->total, st->running, st->waiting};
    for (int i = 0; i < 3; ++i) {
        if (data) {
            snprintf(buf, sizeof(buf), "%d", values[i]);
        } else {
            strcpy(buf, "-");
        }
        set_text_if_changed(s_stat_value[i], buf);
    }
    lv_obj_set_style_border_width(s_stat_card[2], data && st->waiting > 0 ? 3 : 0, 0);
    lv_obj_set_style_text_color(s_stat_value[2], lv_color_hex(data && st->waiting > 0 ? COL_ACCENT : COL_TEXT), 0);
    lv_obj_set_style_text_color(s_stat_value[1], lv_color_hex(data && st->running > 0 ? COL_OK : COL_TEXT), 0);

    if (data) {
        char today[24], total[24];
        fmt_count(today, sizeof(today), st->tokens_today);
        fmt_count(total, sizeof(total), st->tokens);
        snprintf(buf, sizeof(buf), "Output tokens today %s   |   since launch %s", today, total);
    } else {
        buf[0] = '\0';
    }
    set_text_if_changed(s_tokens, buf);

    // activity / onboarding
    for (int i = 0; i < BUDDY_MAX_ENTRIES; ++i) {
        const bool show = data && i < st->entry_count;
        set_hidden(s_entries[i], !show);
        if (show) {
            set_text_if_changed(s_entries[i], st->entries[i]);
        }
    }
    if (data && st->entry_count == 0) {
        set_hidden(s_entries[0], false);
        set_text_if_changed(s_entries[0], "No activity yet");
    }
    set_hidden(s_turn, !(data && st->last_turn[0]));
    if (data && st->last_turn[0]) {
        snprintf(buf, sizeof(buf), "Claude: ");
        char turn[BUDDY_TURN_LEN + 16];
        snprintf(turn, sizeof(turn), "%s%s", buf, st->last_turn);
        set_text_if_changed(s_turn, turn);
    }
    set_hidden(s_onboard, data);
    if (!data) {
        char onboard[320];
        if (linked) {
            snprintf(onboard, sizeof(onboard),
                     "Connected. Waiting for the first heartbeat\nfrom Claude desktop...");
        } else {
            snprintf(onboard, sizeof(onboard),
                     "1  Claude desktop: Help > Troubleshooting >\n    Enable Developer Mode\n"
                     "2  Developer > Open Hardware Buddy... > Connect\n"
                     "3  Pick %s and type the code\n    shown on this screen",
                     st->ble_name[0] ? st->ble_name : "Claude-S31-xxxx");
        }
        set_text_if_changed(s_onboard, onboard);
    }

    // footer
    set_text_if_changed(s_footer_name, st->ble_name);
    snprintf(buf, sizeof(buf), LV_SYMBOL_OK " %lu    " LV_SYMBOL_CLOSE " %lu",
             (unsigned long)st->approved, (unsigned long)st->denied);
    set_text_if_changed(s_footer_counts, buf);

    // pairing overlay
    set_hidden(s_pair, !st->passkey_visible);
    if (st->passkey_visible) {
        snprintf(buf, sizeof(buf), "%03lu %03lu", (unsigned long)(st->passkey / 1000),
                 (unsigned long)(st->passkey % 1000));
        set_text_if_changed(s_pair_code, buf);
        lv_obj_move_foreground(s_pair);
    }

    // permission card
    if (linked && st->has_prompt) {
        if (!s_card_visible || strcmp(s_card_id, st->prompt_id) != 0) {
            show_prompt(st);
        }
    } else if (s_card_visible) {
        card_slide(false);
        s_card_id[0] = '\0';
    }

    // decision result for the card on screen
    if (st->decision_seq != s_seen_decision) {
        s_seen_decision = st->decision_seq;
        if (s_card_visible && strcmp(st->decided_id, s_card_id) == 0) {
            if (st->decided_sent) {
                lv_label_set_text(s_card_status, st->decided_approve ? LV_SYMBOL_OK "  Approved - Claude continues"
                                                                     : LV_SYMBOL_CLOSE "  Denied - Claude was told no");
                lv_obj_set_style_text_color(s_card_status,
                                            lv_color_hex(st->decided_approve ? COL_OK : COL_DANGER), 0);
            } else {
                lv_label_set_text(s_card_status, LV_SYMBOL_WARNING "  Not sent: Bluetooth link is down");
                lv_obj_set_style_text_color(s_card_status, lv_color_hex(COL_WARN), 0);
                s_decided = false;
                s_reaction_until_us = 0;
                set_buttons_enabled(true);
            }
        }
    }
}

static void update_mood(const buddy_state_t *st, int64_t now_us)
{
    const bool linked = link_up(st);
    const bool stale = st->have_snapshot && now_us - st->snapshot_us > HEARTBEAT_STALE_US;
    mascot_mood_t mood;
    const char *title;
    char msg[BUDDY_MSG_LEN + 32];
    msg[0] = '\0';

    if (now_us < s_reaction_until_us) {
        mood = s_reaction_mood;
        title = mood == MASCOT_HAPPY ? "Approved!" : "Denied";
    } else if (!linked) {
        mood = MASCOT_SLEEP;
        title = "Waiting for Claude";
        snprintf(msg, sizeof(msg), "Advertising as %s", st->ble_name[0] ? st->ble_name : "...");
    } else if (s_card_visible && !s_decided) {
        mood = MASCOT_WAITING;
        title = "Needs your OK";
    } else if (!st->have_snapshot) {
        mood = MASCOT_IDLE;
        title = "Hello!";
    } else if (stale) {
        mood = MASCOT_SLEEP;
        title = "No heartbeat";
        strcpy(msg, "Desktop app quiet for 30 s");
    } else if (st->waiting > 0) {
        mood = MASCOT_WAITING;
        title = "Needs your OK";
    } else if (st->running > 0) {
        mood = MASCOT_WORKING;
        static char working[32];
        snprintf(working, sizeof(working), "Working on %d tasks", st->running);
        title = st->running > 1 ? working : "Working...";
    } else if (st->total == 0) {
        mood = MASCOT_SLEEP;
        title = "Napping";
        strcpy(msg, "No sessions open");
    } else {
        mood = MASCOT_IDLE;
        title = "All quiet";
    }
    if (!msg[0] && linked && st->msg[0]) {
        strlcpy(msg, st->msg, sizeof(msg));
    }
    mascot_set_mood(mood);
    set_text_if_changed(s_mood_label, title);
    set_text_if_changed(s_msg_label, msg);
}

void ui_update(void)
{
    const int64_t now_us = esp_timer_get_time();
    const bool changed = buddy_state_copy_if_changed(&s_st, &s_seen_version);
    if (changed) {
        update_header(&s_st);
        update_body(&s_st);
    }
    if (changed || now_us - s_last_tick_us >= 250000) {
        s_last_tick_us = now_us;
        update_clock(&s_st, now_us);
        update_mood(&s_st, now_us);
        if (s_card_visible && !s_decided) {
            const int secs = (int)((now_us - s_card_since_us) / 1000000);
            char buf[16];
            snprintf(buf, sizeof(buf), "%d:%02d", secs / 60, secs % 60);
            set_text_if_changed(s_card_timer, buf);
        }
    }
}
