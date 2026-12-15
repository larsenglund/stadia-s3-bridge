// Bluetooth LE side. See pads.h.

#include "pads.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "debug_if.h"
#include "esp_log.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

void ble_store_config_init(void);   // NimBLE's NVS-backed bond store (no public header in ESP-IDF 5.5)

static const char *TAG = "pads";

#define UUID_HID_SERVICE 0x1812
#define UUID_REPORT_MAP 0x2A4B
#define UUID_REPORT 0x2A4D
#define UUID_REPORT_REF 0x2908
#define UUID_CCCD 0x2902
#define UUID_BATTERY_SERVICE 0x180F
#define UUID_BATTERY_LEVEL 0x2A19
#define APPEARANCE_GAMEPAD 0x03C4

#define STADIA_INPUT_REPORT_ID 3
#define STADIA_RUMBLE_REPORT_ID 5
#define REPORT_TYPE_INPUT 1
#define REPORT_TYPE_OUTPUT 2

#define MAX_CHRS 24
#define REPORT_MAP_MAX 512

typedef enum { PAD_FREE = 0, PAD_CONNECTING, PAD_SECURING, PAD_SETUP, PAD_READY } pad_state_t;

// A pad that connects but never finishes encryption (seen once: no ENC_CHANGE at all, link kept up) or
// setup would hold its slot forever. Past these limits the link is dropped and the pad reconnects.
#define PAD_CONN_ITVL 6              // connection interval, units of 1.25 ms: 7.5 ms, BLE's shortest
#define PAD_CONN_ITVL_MAX 12         // 15 ms: the slowest fast_link() accepts
#define SECURING_TIMEOUT_MS 5000    // normally ~0.1-1.2 s
#define SETUP_TIMEOUT_MS 30000      // normally up to ~16 s: pads are set up one at a time
// A connect attempt times out by itself after 10 s (ble_gap_connect below). This catches an attempt whose
// result never reached gap_event, which would block every other pad: the bridge connects one at a time.
#define CONNECTING_TIMEOUT_MS 15000

typedef struct {
    pad_state_t state;
    uint32_t state_since_ms;  // now_ms() when CONNECTING, SECURING or SETUP began
    uint16_t conn;
    ble_addr_t addr;
    uint16_t input_handle;    // value handle of input report 3
    uint16_t rumble_handle;   // value handle of output report 5
    uint16_t battery_handle;  // value handle of the Battery Level characteristic (0 if none)
    bool battery_notify;      // the pad sends level changes itself; otherwise it is re-read
    bool rumble_no_rsp;
    uint8_t rumble_sent[2];
    bool rumble_valid;
} pad_t;

// Per-slot details for the status request; unlike pad_t these survive a disconnect.
typedef struct {
    ble_addr_t addr;          // last pad in this slot
    char name[20];            // its advertised name, if seen this session
    uint8_t battery;          // percent, 0xFF = unknown
    int8_t rssi;              // dBm while connected, 0 = unknown
    uint16_t conn_itvl;       // units of 1.25 ms while connected, 0 = none
    uint32_t last_input_ms;   // now_ms() of the last input report, 0 = none
} slot_info_t;
static slot_info_t s_info[PADS_MAX];

typedef enum { EV_ENCRYPTED, EV_DISCONNECTED, EV_CONNECT_FAILED, EV_BATTERY_READ } ev_type_t;
#define BATTERY_READ_MS (5u * 60u * 1000u)
typedef struct {
    ev_type_t type;
    uint8_t slot;
    int reason;
} ev_t;

static pads_callbacks_t s_cb;
static pad_t s_pads[PADS_MAX];
static uint8_t s_own_addr_type;
static volatile bool s_synced;
static volatile bool s_pairing = true;
static volatile bool s_connecting;
static QueueHandle_t s_events;

// Pads Windows asked to turn off. Dropping the link isn't enough: the pad just advertises again. So the
// bridge ignores a blocked pad while it keeps advertising, and lets it back in once it has been quiet
// (asleep) and then advertises again (someone pressed its button).
#define QUIET_MS 3000
typedef struct {
    bool active, quiet_logged;
    ble_addr_t addr;
    uint32_t since_ms, last_seen_ms;
} block_t;
static block_t s_block[PADS_MAX];
static volatile pads_host_t s_host = PADS_HOST_ACTIVE;

static uint32_t now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}
static volatile uint32_t s_adv_devices;
static volatile int8_t s_adv_best_rssi = -128;

static int gap_event(struct ble_gap_event *event, void *arg);
static void scan_start(void);

static const char *addr_str(const ble_addr_t *a, char buf[24])
{
    snprintf(buf, 24, "%02x:%02x:%02x:%02x:%02x:%02x/%u", a->val[5], a->val[4], a->val[3], a->val[2], a->val[1],
             a->val[0], a->type);
    return buf;
}

static int slot_by_conn(uint16_t conn)
{
    for (int i = 0; i < PADS_MAX; i++) {
        if (s_pads[i].state != PAD_FREE && s_pads[i].conn == conn) {
            return i;
        }
    }
    return -1;
}

static int free_slot(void)
{
    for (int i = 0; i < PADS_MAX; i++) {
        if (s_pads[i].state == PAD_FREE) {
            return i;
        }
    }
    return -1;
}

// Fixed player per pad: slot i's owner address is kept in NVS ("pads"/"slot<i>"), so a pad keeps its
// player number whatever order the pads wake up in.
static ble_addr_t s_owner[PADS_MAX];
static bool s_owner_set[PADS_MAX];

static void owners_load(void)
{
    nvs_handle_t h;
    if (nvs_open("pads", NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    for (int i = 0; i < PADS_MAX; i++) {
        char key[8];
        snprintf(key, sizeof(key), "slot%d", i);
        size_t len = sizeof(ble_addr_t);
        s_owner_set[i] = nvs_get_blob(h, key, &s_owner[i], &len) == ESP_OK && len == sizeof(ble_addr_t);
        if (s_owner_set[i]) {
            char a[24];
            snprintf(a, sizeof(a), "%02x:%02x:%02x:%02x:%02x:%02x", s_owner[i].val[5], s_owner[i].val[4],
                     s_owner[i].val[3], s_owner[i].val[2], s_owner[i].val[1], s_owner[i].val[0]);
            ESP_LOGI(TAG, "player %d belongs to pad %s", i + 1, a);
        }
    }
    nvs_close(h);
}

static void owners_write(void);

static void owner_save(int slot, const ble_addr_t *addr)
{
    if (s_owner_set[slot] && ble_addr_cmp(&s_owner[slot], addr) == 0) {
        return;
    }
    // A pad owns one slot only.
    for (int i = 0; i < PADS_MAX; i++) {
        if (i != slot && s_owner_set[i] && ble_addr_cmp(&s_owner[i], addr) == 0) {
            s_owner_set[i] = false;
        }
    }
    s_owner[slot] = *addr;
    s_owner_set[slot] = true;
    owners_write();
    ESP_LOGI(TAG, "slot %d now belongs to this pad", slot);
}

static void owners_write(void)
{
    nvs_handle_t h;
    if (nvs_open("pads", NVS_READWRITE, &h) == ESP_OK) {
        for (int i = 0; i < PADS_MAX; i++) {
            char key[8];
            snprintf(key, sizeof(key), "slot%d", i);
            if (s_owner_set[i]) {
                nvs_set_blob(h, key, &s_owner[i], sizeof(ble_addr_t));
            } else {
                nvs_erase_key(h, key);
            }
        }
        nvs_commit(h);
        nvs_close(h);
    }
}

static void owners_clear(void)
{
    memset(s_owner_set, 0, sizeof(s_owner_set));
    nvs_handle_t h;
    if (nvs_open("pads", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
}

// The pad's own slot if it has one and it's free; otherwise a free slot nobody owns; otherwise any free
// slot (taking over a slot whose pad has been forgotten or is away). -1 if all are busy.
static int pick_slot(const ble_addr_t *addr)
{
    for (int i = 0; i < PADS_MAX; i++) {
        if (s_owner_set[i] && ble_addr_cmp(&s_owner[i], addr) == 0) {
            return s_pads[i].state == PAD_FREE ? i : -1;
        }
    }
    for (int i = 0; i < PADS_MAX; i++) {
        if (s_pads[i].state == PAD_FREE && !s_owner_set[i]) {
            return i;
        }
    }
    return free_slot();
}

static bool is_bonded(const ble_addr_t *addr)
{
    struct ble_store_key_sec key = {0};
    struct ble_store_value_sec value;
    key.peer_addr = *addr;
    return ble_store_read_peer_sec(&key, &value) == 0;
}

static bool already_connected(const ble_addr_t *addr)
{
    for (int i = 0; i < PADS_MAX; i++) {
        if (s_pads[i].state != PAD_FREE && ble_addr_cmp(&s_pads[i].addr, addr) == 0) {
            return true;
        }
    }
    return false;
}

// --- Scanning ------------------------------------------------------------------------------------

// Advertisers seen recently. A pad splits its data between the advertisement (connectable, flags,
// maybe the HID UUID) and the scan response (often the name), so both are merged per address before
// deciding. Entries are reused round-robin.
#define SEEN_MAX 32
typedef struct {
    ble_addr_t addr;
    bool used, connectable, hid, gamepad, logged;
    char name[24];
} seen_t;
static seen_t s_seen[SEEN_MAX];
static int s_seen_next;

static seen_t *seen_get(const ble_addr_t *addr, bool *is_new)
{
    for (int i = 0; i < SEEN_MAX; i++) {
        if (s_seen[i].used && ble_addr_cmp(&s_seen[i].addr, addr) == 0) {
            *is_new = false;
            return &s_seen[i];
        }
    }
    seen_t *e = &s_seen[s_seen_next];
    s_seen_next = (s_seen_next + 1) % SEEN_MAX;
    memset(e, 0, sizeof(*e));
    e->used = true;
    e->addr = *addr;
    *is_new = true;
    return e;
}

static void handle_adv(const struct ble_gap_disc_desc *d)
{
    bool is_new;
    seen_t *e = seen_get(&d->addr, &is_new);
    if (is_new) {
        s_adv_devices++;
    }
    if (d->rssi > s_adv_best_rssi && d->rssi < 20) {
        s_adv_best_rssi = d->rssi;
    }
    const bool dir = d->event_type == BLE_HCI_ADV_RPT_EVTYPE_DIR_IND;
    if (d->event_type == BLE_HCI_ADV_RPT_EVTYPE_ADV_IND || dir) {
        e->connectable = true;
    }
    struct ble_hs_adv_fields f;
    if (d->length_data && ble_hs_adv_parse_fields(&f, d->data, d->length_data) == 0) {
        for (int i = 0; i < f.num_uuids16; i++) {
            e->hid |= ble_uuid_u16(&f.uuids16[i].u) == UUID_HID_SERVICE;
        }
        if (f.appearance_is_present && f.appearance == APPEARANCE_GAMEPAD) {
            e->gamepad = true;
        }
        if (f.name && f.name_len && !e->name[0]) {
            const size_t n = f.name_len < sizeof(e->name) - 1 ? f.name_len : sizeof(e->name) - 1;
            memcpy(e->name, f.name, n);
            e->name[n] = 0;
        }
    }
    for (int i = 0; i < PADS_MAX; i++) {
        block_t *b = &s_block[i];
        if (b->active && ble_addr_cmp(&b->addr, &d->addr) == 0) {
            const uint32_t t = now_ms();
            if (t - b->last_seen_ms > QUIET_MS) {
                ESP_LOGI(TAG, "turned-off pad advertises again after %" PRIu32 " s quiet: letting it reconnect",
                         (t - b->last_seen_ms) / 1000);
                b->active = false;
                break;
            }
            b->last_seen_ms = t;
            return;
        }
    }
    const bool bonded = is_bonded(&d->addr);
    const bool stadia = strncmp(e->name, "Stadia", 6) == 0 || (e->hid && e->gamepad);
    const bool interesting = e->hid || e->gamepad || bonded || dir || stadia;

    char a[24];
    if (!e->logged && (interesting || e->name[0])) {
        e->logged = true;
        ESP_LOGI(TAG, "adv %s rssi %d name '%s' connectable %d hid %d gamepad %d bonded %d", addr_str(&d->addr, a),
                 d->rssi, e->name, e->connectable, e->hid, e->gamepad, bonded);
    }

    const bool pairing = s_pairing && s_host == PADS_HOST_ACTIVE;
    if (!e->connectable || !(bonded || (pairing && stadia)) || already_connected(&d->addr) || s_connecting ||
        s_host == PADS_HOST_ABSENT) {
        return;
    }
    const int slot = pick_slot(&d->addr);
    if (slot < 0) {
        return;
    }
    ble_gap_disc_cancel();
    pad_t *p = &s_pads[slot];
    memset(p, 0, sizeof(*p));
    p->state = PAD_CONNECTING;
    p->state_since_ms = now_ms();
    p->addr = d->addr;
    if (ble_addr_cmp(&s_info[slot].addr, &d->addr) != 0) {
        memset(&s_info[slot], 0, sizeof(s_info[slot]));
        s_info[slot].addr = d->addr;
        s_info[slot].battery = 0xFF;
    }
    if (e->name[0]) {
        strlcpy(s_info[slot].name, e->name, sizeof(s_info[slot].name));
    }
    s_connecting = true;
    e->logged = false;   // log it again next time it's seen
    ESP_LOGI(TAG, "slot %d: connecting to %s '%s' (%s)", slot, addr_str(&d->addr, a), e->name,
             bonded ? "bonded" : "new");
    // Connect at NimBLE's default interval (30-50 ms): asking for 7.5 ms here made pads that connected while
    // others were busy never finish encryption. fast_link() speeds the link up once the pad is set up.
    int rc = ble_gap_connect(s_own_addr_type, &d->addr, 10000, NULL, gap_event, (void *)(intptr_t)slot);
    if (rc != 0) {
        ESP_LOGW(TAG, "ble_gap_connect failed: %d", rc);
        p->state = PAD_FREE;
        s_connecting = false;
        scan_start();
    }
}

static void scan_start(void)
{
    if (!s_synced || s_connecting || ble_gap_disc_active() || free_slot() < 0 || s_host == PADS_HOST_ABSENT) {
        return;
    }
    struct ble_gap_disc_params params = {
        .itvl = 0x60,       // 60 ms
        .window = 0x30,     // 30 ms: leave air time for connected pads
        .filter_policy = BLE_HCI_SCAN_FILT_NO_WL,
        .limited = 0,
        .passive = 0,       // active: scan responses carry the name
        .filter_duplicates = 0,   // the controller's filter would drop the scan response
    };
    int rc = ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "scan start failed: %d", rc);
    } else {
        ESP_LOGI(TAG, "scanning (pairing %s)", s_pairing ? "on" : "off");
    }
}

// --- GAP events (host task) -----------------------------------------------------------------------

static void report_battery(int slot, uint8_t percent)
{
    s_info[slot].battery = percent;
    if (s_cb.battery) {
        s_cb.battery((uint8_t)slot, percent);
    }
}

static void post(ev_type_t type, int slot, int reason)
{
    ev_t ev = {.type = type, .slot = (uint8_t)slot, .reason = reason};
    xQueueSend(s_events, &ev, 0);
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    const int arg_slot = (int)(intptr_t)arg;
    struct ble_gap_conn_desc desc;
    int slot, rc;

    switch (event->type) {
    case BLE_GAP_EVENT_DISC:
        handle_adv(&event->disc);
        return 0;

    case BLE_GAP_EVENT_DISC_COMPLETE:
        // The scan can end by itself (seen after a pad connected), not only when we cancel it.
        ESP_LOGI(TAG, "scan ended, reason %d", event->disc_complete.reason);
        if (!s_connecting) {
            scan_start();
        }
        return 0;

    case BLE_GAP_EVENT_CONNECT:
        s_connecting = false;
        if (event->connect.status != 0) {
            ESP_LOGW(TAG, "slot %d: connect failed, status %d", arg_slot, event->connect.status);
            post(EV_CONNECT_FAILED, arg_slot, event->connect.status);
            return 0;
        }
        s_pads[arg_slot].conn = event->connect.conn_handle;
        s_pads[arg_slot].state_since_ms = now_ms();
        if (ble_gap_conn_find(event->connect.conn_handle, &desc) == 0) {
            s_info[arg_slot].conn_itvl = desc.conn_itvl;
        }
        s_pads[arg_slot].state = PAD_SECURING;
        ESP_LOGI(TAG, "slot %d: connected (conn %u), starting encryption", arg_slot, event->connect.conn_handle);
        rc = ble_gap_security_initiate(event->connect.conn_handle);
        if (rc != 0) {
            // Seen: 6 (BLE_HS_ENOMEM) when several pads connect at once. The pad usually starts encryption
            // itself anyway; when nothing happens, the SECURING_TIMEOUT_MS check in pads_poll reconnects it.
            ESP_LOGW(TAG, "slot %d: starting encryption returned %d", arg_slot, rc);
        }
        scan_start();
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        slot = slot_by_conn(event->enc_change.conn_handle);
        if (slot < 0) {
            return 0;
        }
        if (event->enc_change.status == 0 && ble_gap_conn_find(event->enc_change.conn_handle, &desc) == 0) {
            ESP_LOGI(TAG, "slot %d: encrypted, bonded %d, key size %u", slot, desc.sec_state.bonded,
                     desc.sec_state.key_size);
            // A bonded pad also asks for encryption itself, so this can come twice: set up once.
            if (s_pads[slot].state == PAD_SECURING) {
                s_pads[slot].state_since_ms = now_ms();
                s_pads[slot].state = PAD_SETUP;
                post(EV_ENCRYPTED, slot, 0);
            }
        } else {
            ESP_LOGW(TAG, "slot %d: encryption failed, status %d", slot, event->enc_change.status);
            ble_gap_terminate(event->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING:
        // The pad lost its bond with us (e.g. it was re-paired elsewhere): forget ours and pair again.
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        ESP_LOGI(TAG, "repeat pairing: old bond deleted");
        return BLE_GAP_REPEAT_PAIRING_RETRY;

    case BLE_GAP_EVENT_PASSKEY_ACTION:
        ESP_LOGW(TAG, "passkey action %d requested (not supported)", event->passkey.params.action);
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        slot = slot_by_conn(event->disconnect.conn.conn_handle);
        if (slot < 0 && arg_slot >= 0 && arg_slot < PADS_MAX && s_pads[arg_slot].state == PAD_CONNECTING) {
            // A link that dropped before BLE_GAP_EVENT_CONNECT reached us (seen: reason 0x23e, "connection
            // failed to be established", with four pads waking at once). Without this the slot stayed
            // "connecting" for good, and as the bridge connects one pad at a time, no other pad got in.
            ESP_LOGW(TAG, "slot %d: connection failed to be established, reason 0x%x", arg_slot,
                     event->disconnect.reason);
            s_connecting = false;
            post(EV_CONNECT_FAILED, arg_slot, event->disconnect.reason);
            return 0;
        }
        ESP_LOGI(TAG, "slot %d: disconnected, reason 0x%x", slot, event->disconnect.reason);
        if (slot >= 0) {
            post(EV_DISCONNECTED, slot, event->disconnect.reason);
        }
        return 0;

    case BLE_GAP_EVENT_CONN_UPDATE_REQ:
    case BLE_GAP_EVENT_L2CAP_UPDATE_REQ:
        // A pad asking for its own interval: accepted as asked (a pad that asked once got 7.5 ms, below the
        // 13.75 ms the controller allows the bridge). Pads rarely ask; logged to see when they do.
        ESP_LOGI(TAG, "slot %d: pad asks for %u-%u x1.25 ms, latency %u, timeout %u ms (%s)",
                 slot_by_conn(event->conn_update_req.conn_handle), event->conn_update_req.peer_params->itvl_min,
                 event->conn_update_req.peer_params->itvl_max, event->conn_update_req.peer_params->latency,
                 event->conn_update_req.peer_params->supervision_timeout * 10,
                 event->type == BLE_GAP_EVENT_CONN_UPDATE_REQ ? "LL" : "L2CAP");
        return 0;

    case BLE_GAP_EVENT_CONN_UPDATE:
        if (event->conn_update.status != 0) {
            ESP_LOGW(TAG, "slot %d: connection update failed, status %d", slot_by_conn(event->conn_update.conn_handle),
                     event->conn_update.status);
        }
        if (ble_gap_conn_find(event->conn_update.conn_handle, &desc) == 0) {
            slot = slot_by_conn(event->conn_update.conn_handle);
            if (slot >= 0) {
                s_info[slot].conn_itvl = desc.conn_itvl;
            }
            ESP_LOGI(TAG, "slot %d: connection interval %u.%02u ms, latency %u, timeout %u ms",
                     slot_by_conn(event->conn_update.conn_handle), desc.conn_itvl * 125 / 100,
                     desc.conn_itvl * 125 % 100, desc.conn_latency, desc.supervision_timeout * 10);
        }
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "slot %d: MTU %u", slot_by_conn(event->mtu.conn_handle), event->mtu.value);
        return 0;

    case BLE_GAP_EVENT_NOTIFY_RX: {
        slot = slot_by_conn(event->notify_rx.conn_handle);
        if (slot < 0 || s_pads[slot].state != PAD_READY) {
            return 0;
        }
        if (event->notify_rx.attr_handle == s_pads[slot].battery_handle && s_pads[slot].battery_handle) {
            uint8_t level = 0;
            os_mbuf_copydata(event->notify_rx.om, 0, 1, &level);
            ESP_LOGI(TAG, "slot %d: battery %u%%", slot, level);
            if (s_cb.battery) {
                report_battery(slot, level);
            }
            return 0;
        }
        if (event->notify_rx.attr_handle != s_pads[slot].input_handle) {
            return 0;
        }
        uint8_t buf[32];
        uint16_t len = OS_MBUF_PKTLEN(event->notify_rx.om);
        if (len > sizeof(buf)) {
            len = sizeof(buf);
        }
        os_mbuf_copydata(event->notify_rx.om, 0, len, buf);
        if (s_cb.input) {
            s_cb.input((uint8_t)slot, buf, len);
        }
        s_info[slot].last_input_ms = now_ms();
        if (s_info[slot].last_input_ms == 0) {
            s_info[slot].last_input_ms = 1;
        }
        return 0;
    }

    default:
        return 0;
    }
}

// --- Blocking GATT helpers (worker task; callbacks run on the host task) ---------------------------

static SemaphoreHandle_t s_gatt_sem;
static volatile int s_gatt_status;

typedef struct {
    uint16_t start, end;
} svc_range_t;

typedef struct {
    uint16_t def, val, uuid;
    uint8_t props;
    uint16_t ref, cccd;
} chr_t;

static chr_t s_chrs[MAX_CHRS];
static int s_nchrs;
static uint8_t s_read_buf[REPORT_MAP_MAX];
static uint16_t s_read_len;

static int gatt_wait(int rc)
{
    if (rc != 0) {
        return rc;
    }
    if (xSemaphoreTake(s_gatt_sem, pdMS_TO_TICKS(5000)) != pdTRUE) {
        return BLE_HS_ETIMEOUT;
    }
    return s_gatt_status;
}

static void gatt_done(int status)
{
    s_gatt_status = status;
    xSemaphoreGive(s_gatt_sem);
}

static int on_svc(uint16_t conn, const struct ble_gatt_error *error, const struct ble_gatt_svc *svc, void *arg)
{
    if (error->status == 0) {
        svc_range_t *r = arg;
        r->start = svc->start_handle;
        r->end = svc->end_handle;
    } else {
        gatt_done(error->status == BLE_HS_EDONE ? 0 : error->status);
    }
    return 0;
}

static int on_chr(uint16_t conn, const struct ble_gatt_error *error, const struct ble_gatt_chr *chr, void *arg)
{
    if (error->status == 0) {
        if (s_nchrs < MAX_CHRS) {
            chr_t *c = &s_chrs[s_nchrs++];
            memset(c, 0, sizeof(*c));
            c->def = chr->def_handle;
            c->val = chr->val_handle;
            c->uuid = ble_uuid_u16(&chr->uuid.u);
            c->props = chr->properties;
        }
    } else {
        gatt_done(error->status == BLE_HS_EDONE ? 0 : error->status);
    }
    return 0;
}

static int on_dsc(uint16_t conn, const struct ble_gatt_error *error, uint16_t chr_val, const struct ble_gatt_dsc *dsc,
                  void *arg)
{
    if (error->status == 0) {
        chr_t *c = arg;
        const uint16_t u = ble_uuid_u16(&dsc->uuid.u);
        if (u == UUID_REPORT_REF) {
            c->ref = dsc->handle;
        } else if (u == UUID_CCCD) {
            c->cccd = dsc->handle;
        }
    } else {
        gatt_done(error->status == BLE_HS_EDONE ? 0 : error->status);
    }
    return 0;
}

static int on_read(uint16_t conn, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *arg)
{
    const bool is_long = arg != NULL;
    if (error->status == 0 && attr) {
        uint16_t n = OS_MBUF_PKTLEN(attr->om);
        if (s_read_len + n > sizeof(s_read_buf)) {
            n = sizeof(s_read_buf) - s_read_len;
        }
        os_mbuf_copydata(attr->om, 0, n, s_read_buf + s_read_len);
        s_read_len += n;
        if (!is_long) {
            gatt_done(0);
        }
    } else {
        gatt_done(error->status == BLE_HS_EDONE ? 0 : error->status);
    }
    return 0;
}

static int on_write(uint16_t conn, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *arg)
{
    gatt_done(error->status);
    return 0;
}

// Battery Service: read the level once and subscribe to changes. Missing service is not an error.
static void setup_battery(int slot)
{
    pad_t *p = &s_pads[slot];
    static const ble_uuid16_t bas_uuid = BLE_UUID16_INIT(UUID_BATTERY_SERVICE);
    svc_range_t svc = {0};
    int rc = gatt_wait(ble_gattc_disc_svc_by_uuid(p->conn, &bas_uuid.u, on_svc, &svc));
    if (rc != 0 || svc.start == 0) {
        ESP_LOGI(TAG, "slot %d: no Battery Service (rc %d)", slot, rc);
        return;
    }
    s_nchrs = 0;
    if (gatt_wait(ble_gattc_disc_all_chrs(p->conn, svc.start, svc.end, on_chr, NULL)) != 0) {
        return;
    }
    for (int i = 0; i < s_nchrs; i++) {
        chr_t *c = &s_chrs[i];
        if (c->uuid != UUID_BATTERY_LEVEL) {
            continue;
        }
        p->battery_handle = c->val;
        s_read_len = 0;
        if (gatt_wait(ble_gattc_read(p->conn, c->val, on_read, NULL)) == 0 && s_read_len >= 1) {
            ESP_LOGI(TAG, "slot %d: battery %u%%", slot, s_read_buf[0]);
            if (s_cb.battery) {
                report_battery(slot, s_read_buf[0]);
            }
        }
        if (c->props & BLE_GATT_CHR_PROP_NOTIFY) {
            const uint16_t end = (i + 1 < s_nchrs) ? s_chrs[i + 1].def - 1 : svc.end;
            if (end > c->val && gatt_wait(ble_gattc_disc_all_dscs(p->conn, c->val, end, on_dsc, c)) == 0 && c->cccd) {
                const uint8_t on[2] = {0x01, 0x00};
                rc = gatt_wait(ble_gattc_write_flat(p->conn, c->cccd, on, sizeof(on), on_write, NULL));
                ESP_LOGI(TAG, "slot %d: subscribed to battery level (rc %d)", slot, rc);
                p->battery_notify = rc == 0;
            }
        }
        if (!p->battery_notify) {
            ESP_LOGI(TAG, "slot %d: battery level doesn't notify; reading it every %u min", slot,
                     BATTERY_READ_MS / 60000u);
        }
        return;
    }
}

static void read_battery(int slot)
{
    pad_t *p = &s_pads[slot];
    if (p->state != PAD_READY || !p->battery_handle) {
        return;
    }
    s_read_len = 0;
    if (gatt_wait(ble_gattc_read(p->conn, p->battery_handle, on_read, NULL)) == 0 && s_read_len >= 1) {
        ESP_LOGI(TAG, "slot %d: battery %u%%", slot, s_read_buf[0]);
        if (s_cb.battery) {
            report_battery(slot, s_read_buf[0]);
        }
    }
}

// Discover the HID service, read the Report Map, find input report 3 and output report 5, subscribe.
static int setup_pad(int slot)
{
    pad_t *p = &s_pads[slot];
    const uint16_t conn = p->conn;
    static const ble_uuid16_t hid_uuid = BLE_UUID16_INIT(UUID_HID_SERVICE);
    svc_range_t svc = {0};
    int rc = gatt_wait(ble_gattc_disc_svc_by_uuid(conn, &hid_uuid.u, on_svc, &svc));
    if (rc != 0 || svc.start == 0) {
        ESP_LOGE(TAG, "slot %d: no HID service (rc %d)", slot, rc);
        return rc ? rc : BLE_HS_ENOENT;
    }
    s_nchrs = 0;
    rc = gatt_wait(ble_gattc_disc_all_chrs(conn, svc.start, svc.end, on_chr, NULL));
    if (rc != 0) {
        return rc;
    }
    for (int i = 0; i < s_nchrs; i++) {
        const uint16_t end = (i + 1 < s_nchrs) ? s_chrs[i + 1].def - 1 : svc.end;
        if (s_chrs[i].uuid == UUID_REPORT && end > s_chrs[i].val) {
            rc = gatt_wait(ble_gattc_disc_all_dscs(conn, s_chrs[i].val, end, on_dsc, &s_chrs[i]));
            if (rc != 0) {
                return rc;
            }
        }
    }

    for (int i = 0; i < s_nchrs; i++) {
        chr_t *c = &s_chrs[i];
        if (c->uuid == UUID_REPORT_MAP) {
            s_read_len = 0;
            rc = gatt_wait(ble_gattc_read_long(conn, c->val, 0, on_read, (void *)1));
            ESP_LOGI(TAG, "slot %d: Report Map, %u bytes (rc %d):", slot, s_read_len, rc);
            ESP_LOG_BUFFER_HEX(TAG, s_read_buf, s_read_len);
        } else if (c->uuid == UUID_REPORT && c->ref) {
            s_read_len = 0;
            rc = gatt_wait(ble_gattc_read(conn, c->ref, on_read, NULL));
            if (rc != 0 || s_read_len < 2) {
                ESP_LOGW(TAG, "slot %d: report reference 0x%04x unreadable (rc %d)", slot, c->ref, rc);
                continue;
            }
            const uint8_t id = s_read_buf[0], type = s_read_buf[1];
            ESP_LOGI(TAG, "slot %d: report id %u type %u at handle 0x%04x props 0x%02x cccd 0x%04x", slot, id, type,
                     c->val, c->props, c->cccd);
            if (id == STADIA_INPUT_REPORT_ID && type == REPORT_TYPE_INPUT) {
                p->input_handle = c->val;
                if (c->cccd) {
                    const uint8_t on[2] = {0x01, 0x00};
                    rc = gatt_wait(ble_gattc_write_flat(conn, c->cccd, on, sizeof(on), on_write, NULL));
                    ESP_LOGI(TAG, "slot %d: subscribed to input report %u (rc %d)", slot, id, rc);
                }
            } else if (id == STADIA_RUMBLE_REPORT_ID && type == REPORT_TYPE_OUTPUT) {
                p->rumble_handle = c->val;
                p->rumble_no_rsp = c->props & BLE_GATT_CHR_PROP_WRITE_NO_RSP;
            }
        }
    }
    if (!p->input_handle) {
        ESP_LOGE(TAG, "slot %d: no input report %d", slot, STADIA_INPUT_REPORT_ID);
        return BLE_HS_ENOENT;
    }
    setup_battery(slot);   // optional: a pad without it still works
    return 0;
}

// The pads ask for 7.5 ms themselves after connecting, but not always (on one boot none did, and a stick
// lagged, stuttered and stayed off-centre after release at 45-50 ms). So the bridge asks too, once a pad is
// set up. This ESP32-S3 controller refuses LE Connection Update (HCI 0x12, invalid parameters) unless the
// minimum and maximum interval are equal, and refuses anything under 13.75 ms (measured with four links;
// CONFIG_BT_CTRL_CE_LENGTH_TYPE_CE with 1.25 ms CE lengths made no difference). A pad's own request for
// 7.5 ms is still accepted. So: try exact intervals from 7.5 ms upwards and keep the first it accepts.
static void fast_link(int slot)
{
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(s_pads[slot].conn, &desc) != 0 || desc.conn_itvl <= PAD_CONN_ITVL_MAX) {
        return;
    }
    for (uint16_t itvl = PAD_CONN_ITVL; itvl <= PAD_CONN_ITVL_MAX; itvl++) {
        const struct ble_gap_upd_params params = {
            .itvl_min = itvl,
            .itvl_max = itvl,
            .latency = 0,
            .supervision_timeout = 400,   // 4 s (units of 10 ms), as the pads ask for
            .min_ce_len = 0,
            .max_ce_len = 0,
        };
        const int rc = ble_gap_update_params(s_pads[slot].conn, &params);
        if (rc == 0) {
            ESP_LOGI(TAG, "slot %d: at %u.%02u ms, asking for %u.%02u ms", slot, desc.conn_itvl * 125 / 100,
                     desc.conn_itvl * 125 % 100, itvl * 125 / 100, itvl * 125 % 100);
            return;
        }
        if (rc != BLE_HS_HCI_ERR(BLE_ERR_INV_HCI_CMD_PARMS)) {
            if (rc != BLE_HS_EALREADY) {   // EALREADY: the update asked for 2 s ago is still under way
                ESP_LOGW(TAG, "slot %d: connection update failed: %d", slot, rc);   // retried on the next poll
            }
            return;
        }
    }
    ESP_LOGW(TAG, "slot %d: no interval up to %u.%02u ms accepted", slot, PAD_CONN_ITVL_MAX * 125 / 100,
             PAD_CONN_ITVL_MAX * 125 % 100);
}

static void worker_task(void *arg)
{
    for (;;) {
        ev_t ev;
        if (xQueueReceive(s_events, &ev, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        pad_t *p = &s_pads[ev.slot];
        switch (ev.type) {
        case EV_ENCRYPTED:
            if (setup_pad(ev.slot) == 0) {
                p->state = PAD_READY;
                owner_save(ev.slot, &p->addr);
                ESP_LOGI(TAG, "slot %d: ready", ev.slot);
                fast_link(ev.slot);
                if (s_cb.connected) {
                    s_cb.connected(ev.slot, true);
                }
            } else {
                ble_gap_terminate(p->conn, BLE_ERR_REM_USER_CONN_TERM);
            }
            break;
        case EV_DISCONNECTED: {
            const bool was_ready = p->state == PAD_READY;
            s_info[ev.slot].rssi = 0;
            s_info[ev.slot].conn_itvl = 0;
            memset(p, 0, sizeof(*p));
            if (was_ready && s_cb.connected) {
                s_cb.connected(ev.slot, false);
            }
            scan_start();
            break;
        }
        case EV_BATTERY_READ:
            read_battery(ev.slot);
            break;
        case EV_CONNECT_FAILED:
            memset(p, 0, sizeof(*p));
            scan_start();
            break;
        }
    }
}

// --- Host lifecycle --------------------------------------------------------------------------------

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    uint8_t a[6] = {0};
    ble_hs_id_copy_addr(s_own_addr_type, a, NULL);
    ESP_LOGI(TAG, "BLE up, own address %02x:%02x:%02x:%02x:%02x:%02x", a[5], a[4], a[3], a[2], a[1], a[0]);
    s_synced = true;
    scan_start();
}

static void on_reset(int reason)
{
    s_synced = false;
    ESP_LOGW(TAG, "BLE host reset, reason %d", reason);
}

static void host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void pads_init(const pads_callbacks_t *cb)
{
    s_cb = *cb;
    s_events = xQueueCreate(16, sizeof(ev_t));
    s_gatt_sem = xSemaphoreCreateBinary();
    xTaskCreate(worker_task, "pads", 4096, NULL, 4, NULL);

    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    // "Just works" pairing with bonding; exchange identity keys so bonded pads that use resolvable
    // private addresses are still recognised.
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_store_config_init();
    owners_load();
    nimble_port_freertos_init(host_task);
}

void pads_scan_stats(uint32_t *devices, int8_t *best_rssi)
{
    *devices = s_adv_devices;
    *best_rssi = s_adv_best_rssi;
}

void pads_set_pairing(bool on)
{
    s_pairing = on;
    ESP_LOGI(TAG, "pairing %s", on ? "on" : "off");
    if (s_synced) {
        ble_gap_disc_cancel();
        scan_start();
    }
}

void pads_rumble(uint8_t slot, uint8_t strong, uint8_t weak)
{
    if (slot >= PADS_MAX) {
        return;
    }
    pad_t *p = &s_pads[slot];
    if (p->state != PAD_READY || !p->rumble_handle) {
        return;
    }
    if (p->rumble_valid && p->rumble_sent[0] == strong && p->rumble_sent[1] == weak) {
        return;
    }
    // Output report 5 without the ID: uint16 LE strong, uint16 LE weak (8-bit magnitude << 8, as Bluepad32).
    const uint8_t r[4] = {0x00, strong, 0x00, weak};
    const int rc = p->rumble_no_rsp ? ble_gattc_write_no_rsp_flat(p->conn, p->rumble_handle, r, sizeof(r))
                                    : ble_gattc_write_flat(p->conn, p->rumble_handle, r, sizeof(r), NULL, NULL);
    if (rc == 0) {
        p->rumble_sent[0] = strong;
        p->rumble_sent[1] = weak;
        p->rumble_valid = true;
    }
}

void pads_disconnect(uint8_t slot)
{
    if (slot < PADS_MAX && s_pads[slot].state != PAD_FREE && s_pads[slot].state != PAD_CONNECTING) {
        ble_gap_terminate(s_pads[slot].conn, BLE_ERR_REM_USER_CONN_TERM);
    }
}

void pads_power_off(uint8_t slot)
{
    if (slot >= PADS_MAX || s_pads[slot].state == PAD_FREE || s_pads[slot].state == PAD_CONNECTING) {
        return;
    }
    block_t *b = &s_block[slot];
    b->active = true;
    b->quiet_logged = false;
    b->addr = s_pads[slot].addr;
    b->since_ms = b->last_seen_ms = now_ms();
    ESP_LOGI(TAG, "slot %u: turned off, ignoring the pad until it goes quiet", slot);
    pads_disconnect(slot);
}

void pads_set_host(pads_host_t host)
{
    if (host == s_host) {
        return;
    }
    static const char *const names[] = {"active", "suspended (asleep)", "absent"};
    ESP_LOGI(TAG, "PC is %s", names[host]);
    s_host = host;
    switch (host) {
    case PADS_HOST_ACTIVE:
        // Pads still advertising from before (short sleep) may come straight back.
        for (int i = 0; i < PADS_MAX; i++) {
            s_block[i].active = false;
        }
        scan_start();
        break;
    case PADS_HOST_SUSPENDED:
        // Let the pads sleep; ignore them while they keep advertising, so the next advert after they
        // went quiet means someone pressed a button (that reconnect then wakes the PC).
        for (uint8_t i = 0; i < PADS_MAX; i++) {
            pads_power_off(i);
        }
        break;
    case PADS_HOST_ABSENT:
        ble_gap_disc_cancel();
        if (s_connecting) {
            ble_gap_conn_cancel();
        }
        for (uint8_t i = 0; i < PADS_MAX; i++) {
            pads_disconnect(i);
        }
        break;
    }
}

void pads_poll(void)
{
    const uint32_t t = now_ms();
    static uint32_t last_rssi_ms;
    if (t - last_rssi_ms >= 1000) {
        last_rssi_ms = t;
        for (int i = 0; i < PADS_MAX; i++) {
            int8_t rssi;
            if (s_pads[i].state == PAD_READY && ble_gap_conn_rssi(s_pads[i].conn, &rssi) == 0) {
                s_info[i].rssi = rssi;
            }
        }
    }
    static uint32_t last_battery_ms;
    if (t - last_battery_ms >= BATTERY_READ_MS) {
        last_battery_ms = t;
        for (int i = 0; i < PADS_MAX; i++) {
            if (s_pads[i].state == PAD_READY && s_pads[i].battery_handle && !s_pads[i].battery_notify) {
                post(EV_BATTERY_READ, i, 0);
            }
        }
    }
    // Watchdog: keep scanning whenever a slot is free and no connection is being set up.
    static uint32_t last_check_ms;
    if (t - last_check_ms >= 2000) {
        last_check_ms = t;
        if (s_synced && !s_connecting && !ble_gap_disc_active() && free_slot() >= 0 && s_host != PADS_HOST_ABSENT) {
            ESP_LOGW(TAG, "scan had stopped; restarting it");
            scan_start();
        }
        for (int i = 0; i < PADS_MAX; i++) {
            if (s_pads[i].state == PAD_READY) {
                fast_link(i);   // retry until the controller accepts (it refused while other links were busy)
            }
            const pad_state_t st = s_pads[i].state;
            if (st == PAD_CONNECTING && t - s_pads[i].state_since_ms > CONNECTING_TIMEOUT_MS) {
                ESP_LOGW(TAG, "slot %d: stuck connecting for %" PRIu32 " ms; giving up on this attempt", i,
                         t - s_pads[i].state_since_ms);
                if (s_connecting) {
                    ble_gap_conn_cancel();
                }
                struct ble_gap_conn_desc desc;
                if (ble_gap_conn_find_by_addr(&s_pads[i].addr, &desc) == 0) {
                    ble_gap_terminate(desc.conn_handle, BLE_ERR_REM_USER_CONN_TERM);   // a link we never heard of
                }
                s_connecting = false;
                memset(&s_pads[i], 0, sizeof(s_pads[i]));
                scan_start();
                continue;
            }
            const uint32_t limit = st == PAD_SECURING ? SECURING_TIMEOUT_MS : st == PAD_SETUP ? SETUP_TIMEOUT_MS : 0;
            if (limit && t - s_pads[i].state_since_ms > limit) {
                ESP_LOGW(TAG, "slot %d: stuck %s for %" PRIu32 " ms; dropping the link so it reconnects", i,
                         st == PAD_SECURING ? "in encryption" : "in setup", t - s_pads[i].state_since_ms);
                s_pads[i].state_since_ms = t;   // once per limit, until the disconnect arrives
                ble_gap_terminate(s_pads[i].conn, BLE_ERR_REM_USER_CONN_TERM);
            }
        }
    }
    for (int i = 0; i < PADS_MAX; i++) {
        block_t *b = &s_block[i];
        if (b->active && !b->quiet_logged && t - b->last_seen_ms > QUIET_MS) {
            b->quiet_logged = true;
            ESP_LOGI(TAG, "turned-off pad went quiet; it advertised for %" PRIu32 " s after the link dropped",
                     (b->last_seen_ms - b->since_ms) / 1000);
        }
    }
}

void pads_forget_all(void)
{
    for (uint8_t i = 0; i < PADS_MAX; i++) {
        pads_disconnect(i);
    }
    ble_store_clear();
    owners_clear();
    for (int i = 0; i < PADS_MAX; i++) {
        memset(&s_info[i], 0, sizeof(s_info[i]));
        s_info[i].battery = 0xFF;
    }
    ESP_LOGI(TAG, "all bonds deleted");
}

bool pads_pairing(void)
{
    return s_pairing;
}

void pads_get_status(uint8_t slot, bridge_slot_status_t *out)
{
    memset(out, 0, sizeof(*out));
    if (slot >= PADS_MAX) {
        return;
    }
    const pad_t *p = &s_pads[slot];
    const slot_info_t *in = &s_info[slot];
    out->state = (uint8_t)p->state;
    out->flags = (s_owner_set[slot] ? 0x01 : 0) | (s_block[slot].active ? 0x02 : 0);
    const ble_addr_t *a = p->state != PAD_FREE ? &p->addr : s_owner_set[slot] ? &s_owner[slot] : &in->addr;
    for (int i = 0; i < 6; i++) {
        out->addr[i] = a->val[5 - i];
    }
    const bool same = ble_addr_cmp(a, &in->addr) == 0;
    out->battery = same ? in->battery : 0xFF;
    out->rssi = p->state == PAD_READY ? in->rssi : 0;
    out->conn_itvl_us10 = p->state == PAD_READY ? (uint16_t)(in->conn_itvl * 125) : 0;
    out->input_age_ms = (same && in->last_input_ms) ? now_ms() - in->last_input_ms : 0xFFFFFFFFu;
    if (same) {
        memcpy(out->name, in->name, sizeof(out->name));
    }
}

void pads_forget(uint8_t slot)
{
    if (slot >= PADS_MAX) {
        return;
    }
    ble_addr_t addr;
    bool have = false;
    if (s_pads[slot].state != PAD_FREE) {
        addr = s_pads[slot].addr;
        have = true;
    } else if (s_owner_set[slot]) {
        addr = s_owner[slot];
        have = true;
    }
    pads_disconnect(slot);
    if (have) {
        ble_store_util_delete_peer(&addr);
    }
    s_owner_set[slot] = false;
    owners_write();
    memset(&s_info[slot], 0, sizeof(s_info[slot]));
    s_info[slot].battery = 0xFF;
    s_block[slot].active = false;
    ESP_LOGI(TAG, "slot %u: pad forgotten", slot);
}
