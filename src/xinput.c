// XInput (Xbox 360) TinyUSB class driver, wired or wireless-receiver flavour. See xinput.h.

#include "xinput.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "device/usbd_pvt.h"
#include "esp_log.h"
#include "tusb.h"

static const char *TAG = "xinput";

#define XINPUT_ITF_CLASS 0xFF
#define XINPUT_ITF_SUBCLASS 0x5D
#if BRIDGE_RECEIVER_MODE
#define XINPUT_ITF_PROTOCOL 0x81
#else
#define XINPUT_ITF_PROTOCOL 0x01
#endif
#define XINPUT_EP_SIZE 32

typedef struct {
    uint8_t itf_num;
    uint8_t ep_in, ep_out;
    bool open;
    volatile bool want_connected;    // receiver mode: what the bridge says
    volatile bool told_connected;    // receiver mode: what the host was last told
    volatile bool presence_pending;  // receiver mode: (re)send the presence packet
    CFG_TUSB_MEM_ALIGN uint8_t in_buf[XINPUT_EP_SIZE];
    CFG_TUSB_MEM_ALIGN uint8_t out_buf[XINPUT_EP_SIZE];
} xinput_itf_t;

static xinput_itf_t s_itf[XINPUT_MAX_PLAYERS];
static xinput_callbacks_t s_cb;

void xinput_set_callbacks(const xinput_callbacks_t *cb)
{
    s_cb = *cb;
}

bool xinput_ready(uint8_t player)
{
    return player < XINPUT_MAX_PLAYERS && s_itf[player].open && tud_ready();
}

// Claims the IN endpoint and copies len bytes into its buffer; false if busy.
static bool send_in(uint8_t player, const uint8_t *data, uint16_t len)
{
    xinput_itf_t *p = &s_itf[player];
    const uint8_t rhport = 0;
    if (!usbd_edpt_claim(rhport, p->ep_in)) {
        return false;
    }
    memcpy(p->in_buf, data, len);
    if (!usbd_edpt_xfer(rhport, p->ep_in, p->in_buf, len, false)) {
        usbd_edpt_release(rhport, p->ep_in);
        return false;
    }
    return true;
}

void xinput_set_connected(uint8_t player, bool connected)
{
    if (player >= XINPUT_MAX_PLAYERS) {
        return;
    }
    xinput_itf_t *p = &s_itf[player];
    if (p->want_connected != connected) {
        p->want_connected = connected;
        p->presence_pending = true;
    }
}

void xinput_poll(void)
{
#if BRIDGE_RECEIVER_MODE
    for (uint8_t i = 0; i < XINPUT_MAX_PLAYERS; i++) {
        xinput_itf_t *p = &s_itf[i];
        if (!xinput_ready(i) || !p->presence_pending) {
            continue;
        }
        const bool connected = p->want_connected;
        const uint8_t msg[2] = {0x08, connected ? 0x80 : 0x00};
        if (send_in(i, msg, sizeof(msg))) {
            p->presence_pending = false;
            p->told_connected = connected;
            ESP_LOGI(TAG, "player %u presence -> %s", i + 1, connected ? "connected" : "gone");
        }
    }
#endif
}

bool xinput_send(uint8_t player, const xinput_gamepad_t *pad)
{
    if (!xinput_ready(player)) {
        return false;
    }
    // The wired report; receiver mode wraps it.
    uint8_t r[20] = {0x00, 0x14};
    r[2] = pad->buttons & 0xFF;
    r[3] = pad->buttons >> 8;
    r[4] = pad->left_trigger;
    r[5] = pad->right_trigger;
    const int16_t axes[4] = {pad->lx, pad->ly, pad->rx, pad->ry};
    for (int i = 0; i < 4; i++) {
        r[6 + 2 * i] = (uint16_t)axes[i] & 0xFF;
        r[7 + 2 * i] = (uint16_t)axes[i] >> 8;
    }
#if BRIDGE_RECEIVER_MODE
    xinput_itf_t *p = &s_itf[player];
    if (!p->told_connected || p->presence_pending) {
        return false;
    }
    uint8_t w[29] = {0x00, 0x01, 0x00, 0xF0};
    memcpy(&w[4], r, sizeof(r));
    w[5] = 0x13;
    return send_in(player, w, sizeof(w));
#else
    return send_in(player, r, sizeof(r));
#endif
}

static xinput_itf_t *find_by_ep(uint8_t ep, uint8_t *player)
{
    for (uint8_t i = 0; i < XINPUT_MAX_PLAYERS; i++) {
        if (s_itf[i].open && (s_itf[i].ep_in == ep || s_itf[i].ep_out == ep)) {
            *player = i;
            return &s_itf[i];
        }
    }
    return NULL;
}

static void log_unknown(uint8_t player, const uint8_t *m, uint32_t len)
{
    char hex[3 * 12 + 1] = {0};
    for (uint32_t i = 0; i < len && i < 12; i++) {
        snprintf(&hex[3 * i], 4, "%02x ", m[i]);
    }
    ESP_LOGI(TAG, "player %u: unhandled OUT (%" PRIu32 " bytes): %s", player + 1, len, hex);
}

static void handle_out(uint8_t player, const uint8_t *m, uint32_t len)
{
#if BRIDGE_RECEIVER_MODE
    if (len >= 7 && m[0] == 0x00 && m[1] == 0x01 && m[2] == 0x0F && m[3] == 0xC0) {
        if (s_cb.rumble) {
            s_cb.rumble(player, m[5], m[6]);
        }
    } else if (len >= 4 && m[0] == 0x00 && m[1] == 0x00 && m[2] == 0x08 && m[3] == 0xC0) {
        if (s_cb.power_off) {
            s_cb.power_off(player);
        }
    } else if (len >= 4 && m[0] == 0x00 && m[1] == 0x00 && m[2] == 0x08 && (m[3] & 0xF0) == 0x40) {
        if (s_cb.led) {
            s_cb.led(player, m[3] & 0x0F);
        }
    } else if (len >= 4 && m[0] == 0x08 && m[1] == 0x00 && m[2] == 0x0F && m[3] == 0xC0) {
        s_itf[player].presence_pending = true;   // presence inquiry: answer with the current state
    } else {
        log_unknown(player, m, len);
    }
#else
    if (len >= 5 && m[0] == 0x00 && m[1] == 0x08) {
        if (s_cb.rumble) {
            s_cb.rumble(player, m[3], m[4]);
        }
    } else if (len >= 3 && m[0] == 0x01 && m[1] == 0x03) {
        if (s_cb.led) {
            s_cb.led(player, m[2]);
        }
    } else {
        log_unknown(player, m, len);
    }
#endif
}

// --- usbd_class_driver_t callbacks -------------------------------------------------------------

static void reset_all(void)
{
    for (uint8_t i = 0; i < XINPUT_MAX_PLAYERS; i++) {
        xinput_itf_t *p = &s_itf[i];
        p->open = false;
        p->ep_in = p->ep_out = 0;
        p->told_connected = false;
        p->presence_pending = true;   // tell the host the state again after every (re)configuration
    }
}

static void xi_init(void)
{
    memset(s_itf, 0, sizeof(s_itf));
    reset_all();
}

static bool xi_deinit(void)
{
    reset_all();
    return true;
}

static void xi_reset(uint8_t rhport)
{
    (void)rhport;
    reset_all();
}

static uint16_t xi_open(uint8_t rhport, tusb_desc_interface_t const *itf_desc, uint16_t max_len)
{
    if (itf_desc->bInterfaceClass != XINPUT_ITF_CLASS || itf_desc->bInterfaceSubClass != XINPUT_ITF_SUBCLASS ||
        itf_desc->bInterfaceProtocol != XINPUT_ITF_PROTOCOL) {
        return 0;
    }

    xinput_itf_t *p = NULL;
    uint8_t player = 0;
    for (; player < XINPUT_MAX_PLAYERS; player++) {
        if (!s_itf[player].open) {
            p = &s_itf[player];
            break;
        }
    }
    TU_VERIFY(p, 0);

    // Interface descriptor, then the class-specific descriptor (skipped), then the two endpoints.
    uint8_t const *d = (uint8_t const *)itf_desc;
    uint8_t const *end = d + max_len;
    uint16_t len = tu_desc_len(d);
    d = tu_desc_next(d);
    while (d < end && tu_desc_type(d) != TUSB_DESC_ENDPOINT) {
        len += tu_desc_len(d);
        d = tu_desc_next(d);
    }
    TU_VERIFY(d < end, 0);
    TU_ASSERT(usbd_open_edpt_pair(rhport, d, 2, TUSB_XFER_INTERRUPT, &p->ep_out, &p->ep_in), 0);
    len += 2 * sizeof(tusb_desc_endpoint_t);

    p->itf_num = itf_desc->bInterfaceNumber;
    p->open = true;
    TU_ASSERT(usbd_edpt_xfer(rhport, p->ep_out, p->out_buf, XINPUT_EP_SIZE, false), 0);
    ESP_LOGI(TAG, "player %u opened: itf %u, IN 0x%02x, OUT 0x%02x", player + 1, p->itf_num, p->ep_in, p->ep_out);
    return len;
}

static bool xi_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    (void)rhport;
    (void)stage;
    (void)request;
    return false;   // class requests: none expected; vendor requests go to tud_vendor_control_xfer_cb
}

static bool xi_xfer_cb(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    uint8_t player;
    xinput_itf_t *p = find_by_ep(ep_addr, &player);
    TU_VERIFY(p);
    if (ep_addr == p->ep_out) {
        if (result == XFER_RESULT_SUCCESS) {
            handle_out(player, p->out_buf, xferred_bytes);
        }
        TU_ASSERT(usbd_edpt_xfer(rhport, p->ep_out, p->out_buf, XINPUT_EP_SIZE, false));
    }
    return true;
}

const usbd_class_driver_t xinput_class_driver = {
    .name = "XINPUT",
    .init = xi_init,
    .deinit = xi_deinit,
    .reset = xi_reset,
    .open = xi_open,
    .control_xfer_cb = xi_control_xfer_cb,
    .xfer_cb = xi_xfer_cb,
    .xfer_isr = NULL,
    .sof = NULL,
};
