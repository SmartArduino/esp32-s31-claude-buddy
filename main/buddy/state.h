// SPDX-License-Identifier: Apache-2.0
// Shared device state: written by the BLE/protocol tasks, read by the UI task.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BUDDY_MAX_ENTRIES   6
#define BUDDY_ENTRY_LEN     96
#define BUDDY_MSG_LEN       128
#define BUDDY_ID_LEN        72
#define BUDDY_TOOL_LEN      48
#define BUDDY_HINT_LEN      320
#define BUDDY_TURN_LEN      240
#define BUDDY_NAME_LEN      32

typedef enum {
    BUDDY_LINK_STARTING = 0,
    BUDDY_LINK_ADVERTISING,
    BUDDY_LINK_CONNECTED,   // GATT link up, not encrypted (yet)
    BUDDY_LINK_SECURE,      // LE Secure Connections encryption active
} buddy_link_t;

typedef struct {
    // Bluetooth link
    buddy_link_t link;
    char ble_name[BUDDY_NAME_LEN];   // advertised name, starts with "Claude"
    uint32_t passkey;                 // valid while passkey_visible
    bool passkey_visible;

    // Latest heartbeat snapshot from the desktop app
    bool have_snapshot;
    int64_t snapshot_us;              // esp_timer time of the latest snapshot
    int total, running, waiting;
    char msg[BUDDY_MSG_LEN];
    int entry_count;
    char entries[BUDDY_MAX_ENTRIES][BUDDY_ENTRY_LEN];
    int64_t tokens, tokens_today;

    // Pending permission prompt (only while the snapshot carries one)
    bool has_prompt;
    char prompt_id[BUDDY_ID_LEN];
    char prompt_tool[BUDDY_TOOL_LEN];
    char prompt_hint[BUDDY_HINT_LEN];

    // Result of the latest on-device decision
    uint32_t decision_seq;
    char decided_id[BUDDY_ID_LEN];
    bool decided_approve;
    bool decided_sent;                // false: link was down, nothing sent

    // Latest assistant turn (text preview)
    char last_turn[BUDDY_TURN_LEN];
    uint32_t turn_seq;

    // Identity / clock
    char owner[BUDDY_NAME_LEN];
    char device_name[BUDDY_NAME_LEN];
    bool time_valid;
    int64_t epoch_at_sync;            // UTC seconds sent by the desktop
    int64_t sync_us;                  // esp_timer time when it arrived
    int32_t tz_offset_s;

    // Counters
    uint32_t approved, denied;

    uint32_t version;                 // bumped on every change
} buddy_state_t;

void buddy_state_init(void);

/** Lock, mutate via the returned pointer, then buddy_state_commit(). */
buddy_state_t *buddy_state_begin(void);
void buddy_state_commit(void);

/** Copy the whole state if it changed since *seen_version. */
bool buddy_state_copy_if_changed(buddy_state_t *out, uint32_t *seen_version);

/** Persist the display name set by the desktop's {"cmd":"name"}. */
void buddy_state_save_device_name(const char *name);

/** Copy src into dst (size n) without splitting a UTF-8 sequence. */
void buddy_copy_utf8(char *dst, const char *src, size_t n);

#ifdef __cplusplus
}
#endif
