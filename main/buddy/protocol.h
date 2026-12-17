// SPDX-License-Identifier: Apache-2.0
// Claude desktop Hardware Buddy protocol (see the claude-desktop-buddy REFERENCE.md).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t protocol_start(void);

/** Queue one received JSON line (copied). Safe from the NimBLE host task. */
void protocol_post_line(const char *data, size_t len);

/** Queue a permission decision for the prompt with this id. Safe from the UI task. */
void protocol_request_decision(const char *prompt_id, bool approve);

#ifdef __cplusplus
}
#endif
