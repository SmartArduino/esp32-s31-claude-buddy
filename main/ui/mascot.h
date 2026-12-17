// SPDX-License-Identifier: Apache-2.0
// "Spark": an original little desk creature that mirrors what the agent is doing.
#pragma once
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MASCOT_SLEEP = 0,  // no desktop link / no sessions
    MASCOT_IDLE,       // linked, nothing running
    MASCOT_WORKING,    // at least one session generating
    MASCOT_WAITING,    // a permission prompt is blocking
    MASCOT_HAPPY,      // just approved
    MASCOT_SAD,        // just denied
} mascot_mood_t;

lv_obj_t *mascot_create(lv_obj_t *parent);
void mascot_set_mood(mascot_mood_t mood);
mascot_mood_t mascot_get_mood(void);

#ifdef __cplusplus
}
#endif
