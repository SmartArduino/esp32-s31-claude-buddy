// SPDX-License-Identifier: Apache-2.0
// Nordic UART Service peripheral for the Claude desktop "Hardware Buddy" bridge.
#pragma once
#include <stdbool.h>
#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Start NimBLE, register NUS and advertise as "Claude-S31-XXXX".
 *  Each complete '\n'-terminated line received is handed to protocol_post_line(). */
esp_err_t ble_nus_init(void);

/** Send one JSON object; a '\n' is appended. Chunked to the ATT MTU.
 *  Returns false when no subscribed connection exists. Thread-safe. */
bool ble_nus_send_line(const char *json);

/** True when the link is encrypted (LE Secure Connections). */
bool ble_nus_is_secure(void);

/** Erase all stored bonds (desktop "Forget" sends {"cmd":"unpair"}). */
void ble_nus_unpair_all(void);

#ifdef __cplusplus
}
#endif
