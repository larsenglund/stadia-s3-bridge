// XInput (Xbox 360 wired) TinyUSB class driver. See xinput.h.

#include "xinput.h"

#include <inttypes.h>
#include <string.h>

#include "device/usbd_pvt.h"
#include "esp_log.h"
#include "tusb.h"

static const char *TAG = "xinput";

#define XINPUT_ITF_CLASS 0xFF
#define XINPUT_ITF_SUBCLASS 0x5D
#define XINPUT_ITF_PROTOCOL 0x01
#define XINPUT_EP_SIZE 32

typedef struct {
    uint8_t itf_num;
    uint8_t ep_in, ep_out;
    bool open;
    CFG_TUSB_MEM_ALIGN uint8_t in_buf[XINPUT_EP_SIZE];
    CFG_TUSB_MEM_ALIGN uint8_t out_buf[XINPUT_EP_SIZE];
} xinput_itf_t;

static xinput_itf_t s_itf[XINPUT_MAX_PLAYERS];
static xinput_rumble_cb_t s_rumble_cb;
static xinput_led_cb_t s_led_cb;

void xinput_set_callbacks(xinput_rumble_cb_t rumble, xinput_led_cb_t led)
{
    s_rumble_cb = rumble;
    s_led_cb = led;
}

bool xinput_ready(uint8_t player)
{
    return player < XINPUT_MAX_PLAYERS && s_itf[player].open && tud_ready();
}

bool xinput_send(uint8_t player, const xinput_gamepad_t *pad)
{
    if (!xinput_ready(player)) {
        return false;
    }
    xinput_itf_t *p = &s_itf[player];
    const uint8_t rhport = 0;
    if (!usbd_edpt_claim(rhport, p->ep_in)) {
        return false;
    }
    if (usbd_edpt_busy(rhport, p->ep_in)) {
        usbd_edpt_release(rhport, p->ep_in);
        return false;
    }
    // 20-byte report: type 0x00, length 0x14, buttons, LT, RT, LX, LY, RX, RY (int16 LE), 6 bytes zero.
    uint8_t *r = p->in_buf;
    memset(r, 0, 20);
    r[0] = 0x00;
    r[1] = 0x14;
    r[2] = pad->buttons & 0xFF;
    r[3] = pad->buttons >> 8;
    r[4] = pad->left_trigger;
    r[5] = pad->right_trigger;
    const int16_t axes[4] = {pad->lx, pad->ly, pad->rx, pad->ry};
    for (int i = 0; i < 4; i++) {
        r[6 + 2 * i] = (uint16_t)axes[i] & 0xFF;
        r[7 + 2 * i] = (uint16_t)axes[i] >> 8;
    }
    return usbd_edpt_xfer(rhport, p->ep_in, r, 20, false);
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

static void handle_out(uint8_t player, const uint8_t *m, uint32_t len)
{
    if (len >= 5 && m[0] == 0x00 && m[1] == 0x08) {
        // Rumble: 00 08 00 <left> <right> 00 00 00
        if (s_rumble_cb) {
            s_rumble_cb(player, m[3], m[4]);
        }
    } else if (len >= 3 && m[0] == 0x01 && m[1] == 0x03) {
        // LED ring pattern: 01 03 <pattern>
        if (s_led_cb) {
            s_led_cb(player, m[2]);
        }
    } else {
        ESP_LOGD(TAG, "player %u: unknown OUT message type 0x%02x len %" PRIu32, player, m[0], len);
    }
}

// --- usbd_class_driver_t callbacks -------------------------------------------------------------

static void xi_init(void)
{
    memset(s_itf, 0, sizeof(s_itf));
}

static bool xi_deinit(void)
{
    memset(s_itf, 0, sizeof(s_itf));
    return true;
}

static void xi_reset(uint8_t rhport)
{
    (void)rhport;
    memset(s_itf, 0, sizeof(s_itf));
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

    // Interface descriptor, then the vendor 0x21 descriptor (skipped), then the two endpoints.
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
    ESP_LOGI(TAG, "player %u opened: itf %u, IN 0x%02x, OUT 0x%02x", player, p->itf_num, p->ep_in, p->ep_out);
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

static const usbd_class_driver_t s_driver = {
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

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count)
{
    *driver_count = 1;
    return &s_driver;
}
