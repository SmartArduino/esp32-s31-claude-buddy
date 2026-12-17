// SPDX-License-Identifier: Apache-2.0
// Nordic UART Service peripheral speaking the Claude desktop Hardware Buddy
// protocol: newline-delimited UTF-8 JSON in both directions.
#include "ble_nus.h"
#include "protocol.h"
#include "state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <esp_check.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "host/ble_att.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_mbuf.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

void ble_store_config_init(void);

static const char *TAG = "ble_nus";

// 6e400001-b5a3-f393-e0a9-e50e24dcca9e (little-endian byte order)
static const ble_uuid128_t s_svc_uuid = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e);
static const ble_uuid128_t s_rx_uuid = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x02, 0x00, 0x40, 0x6e);
static const ble_uuid128_t s_tx_uuid = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x03, 0x00, 0x40, 0x6e);

#if CONFIG_BUDDY_BLE_REQUIRE_ENCRYPTION
// Encrypted-only: the first GATT access triggers OS pairing (passkey on LCD).
#define NUS_RX_FLAGS (BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC)
#define NUS_TX_FLAGS (BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC)
#else
#define NUS_RX_FLAGS (BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP)
#define NUS_TX_FLAGS (BLE_GATT_CHR_F_NOTIFY)
#endif

#define RX_LINE_MAX 8192

static uint16_t s_tx_handle;
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_subscribed;
static volatile bool s_secure;
static uint8_t s_own_addr_type;
static SemaphoreHandle_t s_tx_mutex;
static char s_name[BUDDY_NAME_LEN];

// Line reassembly runs only in the NimBLE host task.
static char *s_rx_buf;
static size_t s_rx_len;
static bool s_rx_overflow;

static int gap_event(struct ble_gap_event *event, void *arg);

static void set_link(buddy_link_t link)
{
    buddy_state_t *st = buddy_state_begin();
    st->link = link;
    if (link != BUDDY_LINK_CONNECTED) {
        st->passkey_visible = false;
    }
    buddy_state_commit();
}

static void rx_feed(const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        const char c = (char)data[i];
        if (c == '\n') {
            if (!s_rx_overflow && s_rx_len) {
                protocol_post_line(s_rx_buf, s_rx_len);
            } else if (s_rx_overflow) {
                ESP_LOGW(TAG, "dropped a line longer than %d bytes", RX_LINE_MAX);
            }
            s_rx_len = 0;
            s_rx_overflow = false;
        } else if (c != '\r') {
            if (s_rx_len + 1 >= RX_LINE_MAX) {
                s_rx_overflow = true;
            } else {
                s_rx_buf[s_rx_len++] = c;
            }
        }
    }
}

static int nus_access(uint16_t conn_handle, uint16_t attr_handle,
                      struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    }
    for (const struct os_mbuf *om = ctxt->om; om; om = SLIST_NEXT(om, om_next)) {
        rx_feed(om->om_data, om->om_len);
    }
    return 0;
}

static const struct ble_gatt_svc_def s_services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_svc_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &s_rx_uuid.u,
                .access_cb = nus_access,
                .flags = NUS_RX_FLAGS,
            },
            {
                .uuid = &s_tx_uuid.u,
                .access_cb = nus_access,
                .flags = NUS_TX_FLAGS,
                .val_handle = &s_tx_handle,
            },
            {0},
        },
    },
    {0},
};

static void advertise(void)
{
    struct ble_hs_adv_fields fields = {0};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (uint8_t *)s_name;
    fields.name_len = (uint8_t)strlen(s_name);
    fields.name_is_complete = 1;
    fields.tx_pwr_lvl_is_present = 1;
    fields.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc) {
        ESP_LOGE(TAG, "adv fields rc=%d", rc);
        return;
    }
    struct ble_hs_adv_fields rsp = {0};
    rsp.uuids128 = (ble_uuid128_t *)&s_svc_uuid;
    rsp.num_uuids128 = 1;
    rsp.uuids128_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&rsp);
    if (rc) {
        ESP_LOGE(TAG, "scan rsp fields rc=%d", rc);
        return;
    }
    struct ble_gap_adv_params params = {0};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    params.itvl_min = BLE_GAP_ADV_ITVL_MS(100);
    params.itvl_max = BLE_GAP_ADV_ITVL_MS(150);
    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "adv start rc=%d", rc);
        return;
    }
    set_link(BUDDY_LINK_ADVERTISING);
}

static void on_encryption(uint16_t conn_handle)
{
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(conn_handle, &desc) != 0) {
        return;
    }
    s_secure = desc.sec_state.encrypted;
    ESP_LOGI(TAG, "link encrypted=%d authenticated=%d bonded=%d key=%d",
             desc.sec_state.encrypted, desc.sec_state.authenticated,
             desc.sec_state.bonded, desc.sec_state.key_size);
    if (s_secure) {
        set_link(BUDDY_LINK_SECURE);
    }
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            s_conn = event->connect.conn_handle;
            s_subscribed = false;
            s_secure = false;
            ESP_LOGI(TAG, "connected, handle=%d", s_conn);
            set_link(BUDDY_LINK_CONNECTED);
            // A reconnect with a stored bond may already be encrypted.
            on_encryption(s_conn);
        } else {
            advertise();
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnected, reason=0x%x", event->disconnect.reason);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_subscribed = false;
        s_secure = false;
        s_rx_len = 0;
        s_rx_overflow = false;
        {
            buddy_state_t *st = buddy_state_begin();
            st->has_prompt = false;
            buddy_state_commit();
        }
        advertise();
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (s_conn == BLE_HS_CONN_HANDLE_NONE) {
            advertise();
        }
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_tx_handle) {
            s_subscribed = event->subscribe.cur_notify;
            ESP_LOGI(TAG, "TX notifications %s", s_subscribed ? "on" : "off");
        }
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "MTU %d", event->mtu.value);
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        if (event->enc_change.status == 0) {
            on_encryption(event->enc_change.conn_handle);
        } else {
            ESP_LOGW(TAG, "encryption failed, status=%d", event->enc_change.status);
            buddy_state_t *st = buddy_state_begin();
            st->passkey_visible = false;
            buddy_state_commit();
        }
        return 0;

    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (event->passkey.params.action == BLE_SM_IOACT_DISP) {
            struct ble_sm_io io = {0};
            io.action = BLE_SM_IOACT_DISP;
            io.passkey = esp_random() % 1000000;
            buddy_state_t *st = buddy_state_begin();
            st->passkey = io.passkey;
            st->passkey_visible = true;
            buddy_state_commit();
            ESP_LOGI(TAG, "pairing: passkey shown on screen");
            ble_sm_inject_io(event->passkey.conn_handle, &io);
        } else {
            ESP_LOGW(TAG, "unexpected passkey action %d", event->passkey.params.action);
        }
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        // The desktop lost its keys (e.g. "Forget"): drop ours and pair again.
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }

    default:
        return 0;
    }
}

static void on_reset(int reason)
{
    ESP_LOGE(TAG, "NimBLE reset, reason=%d", reason);
}

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    uint8_t addr[6] = {0};
    ble_hs_id_copy_addr(s_own_addr_type, addr, NULL);
    snprintf(s_name, sizeof(s_name), "Claude-S31-%02X%02X", addr[1], addr[0]);
    ble_svc_gap_device_name_set(s_name);
    buddy_state_t *st = buddy_state_begin();
    strlcpy(st->ble_name, s_name, sizeof(st->ble_name));
    buddy_state_commit();
    ESP_LOGI(TAG, "advertising as %s", s_name);
    advertise();
}

static void host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t ble_nus_init(void)
{
    s_tx_mutex = xSemaphoreCreateMutex();
    s_rx_buf = heap_caps_malloc(RX_LINE_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_rx_buf) {
        s_rx_buf = malloc(RX_LINE_MAX);
    }
    ESP_RETURN_ON_FALSE(s_tx_mutex && s_rx_buf, ESP_ERR_NO_MEM, TAG, "alloc");

    ESP_RETURN_ON_ERROR(nimble_port_init(), TAG, "nimble_port_init");

    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    // LE Secure Connections with MITM: the device displays a 6-digit passkey,
    // the desktop OS asks the user to type it in.
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(s_services);
    ESP_RETURN_ON_FALSE(rc == 0, ESP_FAIL, TAG, "gatts count rc=%d", rc);
    rc = ble_gatts_add_svcs(s_services);
    ESP_RETURN_ON_FALSE(rc == 0, ESP_FAIL, TAG, "gatts add rc=%d", rc);

    ble_store_config_init();
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

bool ble_nus_send_line(const char *json)
{
    if (!json) {
        return false;
    }
    const size_t len = strlen(json);
    char *frame = malloc(len + 1);
    if (!frame) {
        return false;
    }
    memcpy(frame, json, len);
    frame[len] = '\n';
    const size_t total = len + 1;

    bool ok = true;
    xSemaphoreTake(s_tx_mutex, portMAX_DELAY);
    const uint16_t conn = s_conn;
    if (conn == BLE_HS_CONN_HANDLE_NONE || !s_subscribed) {
        ok = false;
    } else {
        const uint16_t mtu = ble_att_mtu(conn);
        const size_t chunk = mtu > 23 ? (size_t)mtu - 3 : 20;
        size_t off = 0;
        while (ok && off < total) {
            const size_t n = total - off < chunk ? total - off : chunk;
            int tries = 0;
            for (;;) {
                // notify_custom consumes the mbuf even when it fails.
                struct os_mbuf *om = ble_hs_mbuf_from_flat(frame + off, (uint16_t)n);
                const int rc = om ? ble_gatts_notify_custom(conn, s_tx_handle, om) : BLE_HS_ENOMEM;
                if (rc == 0) {
                    break;
                }
                if (s_conn != conn || ++tries > 100 || (rc != BLE_HS_ENOMEM && rc != BLE_HS_EBUSY)) {
                    ESP_LOGW(TAG, "notify failed rc=%d", rc);
                    ok = false;
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(5));
            }
            off += n;
        }
    }
    xSemaphoreGive(s_tx_mutex);
    free(frame);
    return ok;
}

bool ble_nus_is_secure(void)
{
    return s_secure;
}

void ble_nus_unpair_all(void)
{
    const int rc = ble_store_clear();
    ESP_LOGI(TAG, "bonds cleared rc=%d", rc);
}
