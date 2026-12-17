// SPDX-License-Identifier: Apache-2.0
// "Spark" mascot built from plain LVGL shapes (no bitmaps): body, antenna,
// eyes with pupils, cheeks and three mouths, plus a few mood props.
#include "mascot.h"
#include <esp_random.h>

#define COL_BODY       0xD97757
#define COL_BODY_DARK  0xB4532F
#define COL_EYE        0xFFF8F0
#define COL_PUPIL      0x2B1A12
#define COL_CHEEK      0xF6A58C
#define COL_TIP        0xFFD3A8
#define COL_GLOW       0xFF8A4C
#define COL_MUTED      0x9C9A92

static lv_obj_t *s_root, *s_fig, *s_body, *s_antenna, *s_tip, *s_shadow;
static lv_obj_t *s_eye[2], *s_pupil[2], *s_cheek[2];
static lv_obj_t *s_mouth_smile, *s_mouth_o, *s_mouth_flat;
static lv_obj_t *s_zzz, *s_alert, *s_dots[3];
static lv_timer_t *s_blink_timer;
static mascot_mood_t s_mood = MASCOT_SLEEP;
static bool s_mood_set;
static int32_t s_eye_h = 52;
static int32_t s_pupil_dx, s_pupil_dy;

static lv_obj_t *blob(lv_obj_t *parent, int32_t w, int32_t h, uint32_t color, int32_t radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

// ---------------------------------------------------------------------------
// animation exec callbacks

static void translate_y_cb(void *var, int32_t v) { lv_obj_set_style_translate_y(var, v, 0); }
static void translate_x_cb(void *var, int32_t v) { lv_obj_set_style_translate_x(var, v, 0); }
static void opa_cb(void *var, int32_t v) { lv_obj_set_style_opa(var, (lv_opa_t)v, 0); }

static void glow_cb(void *var, int32_t v)
{
    lv_obj_set_style_shadow_width(var, v, 0);
    lv_obj_set_style_shadow_spread(var, v / 4, 0);
}

static void place_pupils(void)
{
    for (int i = 0; i < 2; ++i) {
        lv_obj_align(s_pupil[i], LV_ALIGN_CENTER, s_pupil_dx, s_pupil_dy);
    }
}

static void eyes_h_cb(void *var, int32_t v)
{
    for (int i = 0; i < 2; ++i) {
        lv_obj_set_height(s_eye[i], v);
        lv_obj_align(s_eye[i], LV_ALIGN_CENTER, i ? 44 : -44, -12);
    }
    place_pupils();
}

static void pupil_x_cb(void *var, int32_t v)
{
    s_pupil_dx = v;
    place_pupils();
}

// repeat: 0 = once, -1 = forever (ping-pong), n = n ping-pongs
static void run(void *var, lv_anim_exec_xcb_t cb, int32_t from, int32_t to,
                uint32_t ms, uint32_t delay, int repeat, lv_anim_path_cb_t path)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, var);
    lv_anim_set_exec_cb(&a, cb);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_delay(&a, delay);
    lv_anim_set_path_cb(&a, path ? path : lv_anim_path_ease_in_out);
    if (repeat) {
        // One "repeat" here is a full there-and-back cycle.
        lv_anim_set_reverse_duration(&a, ms);
        lv_anim_set_repeat_count(&a, repeat < 0 ? LV_ANIM_REPEAT_INFINITE : (uint32_t)(repeat - 1));
    }
    lv_anim_start(&a);
}

static void blink_timer_cb(lv_timer_t *t)
{
    if (s_mood == MASCOT_IDLE || s_mood == MASCOT_WORKING || s_mood == MASCOT_WAITING) {
        run(s_eye[0], eyes_h_cb, s_eye_h, 4, 80, 0, 1, lv_anim_path_ease_in);
    }
    lv_timer_set_period(t, 2500 + esp_random() % 2500);
}

// ---------------------------------------------------------------------------

lv_obj_t *mascot_create(lv_obj_t *parent)
{
    s_root = lv_obj_create(parent);
    lv_obj_remove_style_all(s_root);
    lv_obj_set_size(s_root, 300, 290);
    lv_obj_remove_flag(s_root, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    s_shadow = blob(s_root, 150, 16, 0x000000, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_opa(s_shadow, LV_OPA_40, 0);
    lv_obj_align(s_shadow, LV_ALIGN_BOTTOM_MID, 0, -18);

    s_fig = lv_obj_create(s_root);
    lv_obj_remove_style_all(s_fig);
    lv_obj_set_size(s_fig, 220, 230);
    lv_obj_align(s_fig, LV_ALIGN_BOTTOM_MID, 0, -26);
    lv_obj_remove_flag(s_fig, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    s_body = blob(s_fig, 200, 166, COL_BODY, 58);
    lv_obj_set_style_bg_grad_color(s_body, lv_color_hex(COL_BODY_DARK), 0);
    lv_obj_set_style_bg_grad_dir(s_body, LV_GRAD_DIR_VER, 0);
    lv_obj_align(s_body, LV_ALIGN_BOTTOM_MID, 0, 0);

    s_antenna = blob(s_fig, 8, 34, COL_BODY_DARK, 4);
    lv_obj_align_to(s_antenna, s_body, LV_ALIGN_OUT_TOP_MID, 0, 8);
    s_tip = blob(s_fig, 24, 24, COL_TIP, LV_RADIUS_CIRCLE);
    lv_obj_set_style_shadow_color(s_tip, lv_color_hex(COL_GLOW), 0);
    lv_obj_set_style_shadow_opa(s_tip, LV_OPA_80, 0);
    lv_obj_align_to(s_tip, s_antenna, LV_ALIGN_OUT_TOP_MID, 0, 6);

    for (int i = 0; i < 2; ++i) {
        s_eye[i] = blob(s_body, 46, s_eye_h, COL_EYE, LV_RADIUS_CIRCLE);
        lv_obj_align(s_eye[i], LV_ALIGN_CENTER, i ? 44 : -44, -12);
        s_pupil[i] = blob(s_eye[i], 22, 26, COL_PUPIL, LV_RADIUS_CIRCLE);
        lv_obj_t *glint = blob(s_pupil[i], 8, 8, COL_EYE, LV_RADIUS_CIRCLE);
        lv_obj_align(glint, LV_ALIGN_TOP_LEFT, 4, 4);
        s_cheek[i] = blob(s_body, 28, 14, COL_CHEEK, LV_RADIUS_CIRCLE);
        lv_obj_set_style_bg_opa(s_cheek[i], LV_OPA_70, 0);
        lv_obj_align(s_cheek[i], LV_ALIGN_CENTER, i ? 70 : -70, 24);
    }
    place_pupils();

    s_mouth_smile = lv_arc_create(s_body);
    lv_obj_set_size(s_mouth_smile, 46, 46);
    lv_obj_set_style_arc_opa(s_mouth_smile, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_mouth_smile, 0, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_mouth_smile, lv_color_hex(COL_PUPIL), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(s_mouth_smile, 5, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_mouth_smile, true, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_mouth_smile, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_mouth_smile, 0, LV_PART_KNOB);
    lv_obj_remove_flag(s_mouth_smile, LV_OBJ_FLAG_CLICKABLE);
    lv_arc_set_angles(s_mouth_smile, 30, 150);
    lv_obj_align(s_mouth_smile, LV_ALIGN_CENTER, 0, 22);

    s_mouth_o = blob(s_body, 20, 22, COL_PUPIL, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_opa(s_mouth_o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(s_mouth_o, lv_color_hex(COL_PUPIL), 0);
    lv_obj_set_style_border_width(s_mouth_o, 5, 0);
    lv_obj_align(s_mouth_o, LV_ALIGN_CENTER, 0, 44);

    s_mouth_flat = blob(s_body, 30, 6, COL_PUPIL, 3);
    lv_obj_align(s_mouth_flat, LV_ALIGN_CENTER, 0, 46);

    s_zzz = lv_label_create(s_root);
    lv_label_set_text(s_zzz, "Z z z");
    lv_obj_set_style_text_font(s_zzz, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_zzz, lv_color_hex(COL_MUTED), 0);
    lv_obj_align(s_zzz, LV_ALIGN_TOP_RIGHT, -6, 18);

    s_alert = blob(s_root, 50, 50, COL_EYE, LV_RADIUS_CIRCLE);
    lv_obj_t *mark = lv_label_create(s_alert);
    lv_label_set_text(mark, "!");
    lv_obj_set_style_text_font(mark, &lv_font_montserrat_40, 0);
    lv_obj_set_style_text_color(mark, lv_color_hex(COL_BODY), 0);
    lv_obj_center(mark);
    lv_obj_align(s_alert, LV_ALIGN_TOP_RIGHT, -12, 14);

    for (int i = 0; i < 3; ++i) {
        s_dots[i] = blob(s_root, 12, 12, COL_MUTED, LV_RADIUS_CIRCLE);
        lv_obj_align(s_dots[i], LV_ALIGN_BOTTOM_MID, (i - 1) * 22, 0);
    }

    s_blink_timer = lv_timer_create(blink_timer_cb, 3000, NULL);
    mascot_set_mood(MASCOT_SLEEP);
    return s_root;
}

static void reset_props(void)
{
    lv_anim_delete(s_fig, NULL);
    lv_anim_delete(s_tip, NULL);
    lv_anim_delete(s_zzz, NULL);
    lv_anim_delete(s_alert, NULL);
    lv_anim_delete(s_eye[0], NULL);
    lv_anim_delete(s_pupil[0], NULL);
    for (int i = 0; i < 3; ++i) {
        lv_anim_delete(s_dots[i], NULL);
        lv_obj_add_flag(s_dots[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_opa(s_dots[i], LV_OPA_COVER, 0);
    }
    lv_obj_set_style_translate_x(s_fig, 0, 0);
    lv_obj_set_style_translate_y(s_fig, 0, 0);
    lv_obj_set_style_translate_y(s_zzz, 0, 0);
    lv_obj_set_style_translate_y(s_alert, 0, 0);
    lv_obj_set_style_opa(s_zzz, LV_OPA_COVER, 0);
    glow_cb(s_tip, 0);
    lv_obj_add_flag(s_zzz, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_alert, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_mouth_smile, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_mouth_o, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_mouth_flat, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 2; ++i) {
        lv_obj_set_style_bg_color(s_eye[i], lv_color_hex(COL_EYE), 0);
        lv_obj_set_style_bg_opa(s_cheek[i], LV_OPA_70, 0);
    }
    s_pupil_dx = 0;
    s_pupil_dy = 0;
}

void mascot_set_mood(mascot_mood_t mood)
{
    if (s_mood_set && mood == s_mood) {
        return;
    }
    s_mood_set = true;
    s_mood = mood;
    reset_props();

    switch (mood) {
    case MASCOT_SLEEP:
        s_eye_h = 6;
        for (int i = 0; i < 2; ++i) {
            lv_obj_set_style_bg_color(s_eye[i], lv_color_hex(COL_PUPIL), 0);
        }
        lv_obj_remove_flag(s_mouth_flat, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_zzz, LV_OBJ_FLAG_HIDDEN);
        run(s_zzz, translate_y_cb, 0, -16, 1600, 0, -1, NULL);
        run(s_fig, translate_y_cb, 0, 5, 2400, 0, -1, NULL);
        break;

    case MASCOT_IDLE:
        s_eye_h = 52;
        lv_arc_set_angles(s_mouth_smile, 30, 150);
        lv_obj_remove_flag(s_mouth_smile, LV_OBJ_FLAG_HIDDEN);
        run(s_fig, translate_y_cb, 0, -7, 1800, 0, -1, NULL);
        break;

    case MASCOT_WORKING:
        s_eye_h = 48;
        lv_arc_set_angles(s_mouth_smile, 50, 130);
        lv_obj_remove_flag(s_mouth_smile, LV_OBJ_FLAG_HIDDEN);
        run(s_pupil[0], pupil_x_cb, -9, 9, 900, 0, -1, NULL);
        run(s_fig, translate_y_cb, 0, -5, 450, 0, -1, NULL);
        run(s_tip, glow_cb, 0, 14, 450, 0, -1, NULL);
        for (int i = 0; i < 3; ++i) {
            lv_obj_remove_flag(s_dots[i], LV_OBJ_FLAG_HIDDEN);
            run(s_dots[i], opa_cb, LV_OPA_20, LV_OPA_COVER, 380, (uint32_t)i * 190, -1, NULL);
        }
        break;

    case MASCOT_WAITING:
        s_eye_h = 56;
        s_pupil_dy = -5;
        lv_obj_remove_flag(s_mouth_o, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_alert, LV_OBJ_FLAG_HIDDEN);
        run(s_alert, translate_y_cb, 0, -10, 500, 0, -1, NULL);
        run(s_tip, glow_cb, 0, 28, 550, 0, -1, NULL);
        run(s_fig, translate_x_cb, -6, 6, 650, 0, -1, NULL);
        break;

    case MASCOT_HAPPY:
        s_eye_h = 14;
        lv_arc_set_angles(s_mouth_smile, 15, 165);
        lv_obj_remove_flag(s_mouth_smile, LV_OBJ_FLAG_HIDDEN);
        for (int i = 0; i < 2; ++i) {
            lv_obj_set_style_bg_opa(s_cheek[i], LV_OPA_COVER, 0);
        }
        run(s_fig, translate_y_cb, 0, -30, 220, 0, 3, lv_anim_path_ease_out);
        break;

    case MASCOT_SAD:
        s_eye_h = 40;
        s_pupil_dy = 8;
        lv_obj_remove_flag(s_mouth_flat, LV_OBJ_FLAG_HIDDEN);
        run(s_fig, translate_y_cb, 0, 8, 400, 0, 0, NULL);
        break;
    }
    eyes_h_cb(NULL, s_eye_h);
}

mascot_mood_t mascot_get_mood(void)
{
    return s_mood;
}
