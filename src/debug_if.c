// Debug interface. See debug_if.h.

#include "debug_if.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "device/usbd_pvt.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

#define LOG_RING_SIZE 16384
#define LOG_XFER_MAX 1024

static char s_ring[LOG_RING_SIZE];
static uint32_t s_head, s_tail;   // monotonic byte counters; the reader is the single consumer
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_prev_vprintf;
static uint8_t s_itf_num;
static debug_cmd_cb_t s_cmd_cb;
static uint8_t s_xfer[LOG_XFER_MAX];
static debug_status_cb_t s_status_cb;

_Static_assert(sizeof(bridge_status_t) <= LOG_XFER_MAX, "status fits the transfer buffer");

void debug_if_set_status_cb(debug_status_cb_t cb)
{
    s_status_cb = cb;
}

static int log_vprintf(const char *fmt, va_list ap)
{
    char line[256];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(line, sizeof(line), fmt, copy);
    va_end(copy);
    if (n > 0) {
        if (n > (int)sizeof(line) - 1) {
            n = sizeof(line) - 1;
        }
        portENTER_CRITICAL_SAFE(&s_lock);
        for (int i = 0; i < n; i++) {
            s_ring[(s_head + i) % LOG_RING_SIZE] = line[i];
        }
        s_head += n;
        portEXIT_CRITICAL_SAFE(&s_lock);
    }
    return s_prev_vprintf ? s_prev_vprintf(fmt, ap) : n;
}

void debug_if_init(uint8_t itf_num, debug_cmd_cb_t cmd_cb)
{
    s_itf_num = itf_num;
    s_cmd_cb = cmd_cb;
    s_prev_vprintf = esp_log_set_vprintf(log_vprintf);
}

static uint16_t take_log(uint16_t max)
{
    uint16_t len = 0;
    portENTER_CRITICAL(&s_lock);
    if (s_head - s_tail > LOG_RING_SIZE) {
        uint32_t lost = s_head - s_tail - LOG_RING_SIZE;
        s_tail = s_head - LOG_RING_SIZE;
        len = (uint16_t)snprintf((char *)s_xfer, max, "[... %lu log bytes dropped]\n", (unsigned long)lost);
    }
    while (len < max && s_tail != s_head) {
        s_xfer[len++] = (uint8_t)s_ring[s_tail++ % LOG_RING_SIZE];
    }
    portEXIT_CRITICAL(&s_lock);
    return len;
}

bool debug_if_vendor_request(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    if (request->bmRequestType_bit.recipient != TUSB_REQ_RCPT_INTERFACE || (request->wIndex & 0xFF) != s_itf_num) {
        return false;
    }
    if (stage != CONTROL_STAGE_SETUP) {
        return true;
    }
    switch (request->bRequest) {
    case DEBUG_REQ_LOG_READ: {
        if (request->bmRequestType_bit.direction != TUSB_DIR_IN) {
            return false;
        }
        uint16_t max = request->wLength < LOG_XFER_MAX ? request->wLength : LOG_XFER_MAX;
        uint16_t len = take_log(max);
        return tud_control_xfer(rhport, request, s_xfer, len);
    }
    case DEBUG_REQ_STATUS: {
        if (request->bmRequestType_bit.direction != TUSB_DIR_IN || !s_status_cb) {
            return false;
        }
        bridge_status_t *st = (bridge_status_t *)s_xfer;
        memset(st, 0, sizeof(*st));
        s_status_cb(st);
        const uint16_t len = request->wLength < sizeof(*st) ? request->wLength : sizeof(*st);
        return tud_control_xfer(rhport, request, s_xfer, len);
    }
    case DEBUG_REQ_REBOOT_DOWNLOAD:
    case DEBUG_REQ_PATTERN:
    case DEBUG_REQ_CONNECT:
    case DEBUG_REQ_PAIRING:
    case DEBUG_REQ_FORGET_ALL:
    case DEBUG_REQ_RUMBLE_TEST:
    case DEBUG_REQ_FORGET_PAD:
        if (request->bmRequestType_bit.direction != TUSB_DIR_OUT) {
            return false;
        }
        if (s_cmd_cb) {
            s_cmd_cb(request->bRequest, request->wValue);
        }
        return tud_control_status(rhport, request);
    default:
        return false;
    }
}

// --- Class driver: claims the zero-endpoint interface so TinyUSB accepts the configuration ---------

static void dbg_init(void) {}
static bool dbg_deinit(void) { return true; }
static void dbg_reset(uint8_t rhport) { (void)rhport; }

static uint16_t dbg_open(uint8_t rhport, tusb_desc_interface_t const *itf_desc, uint16_t max_len)
{
    (void)rhport;
    (void)max_len;
    if (itf_desc->bInterfaceClass != TUSB_CLASS_VENDOR_SPECIFIC || itf_desc->bInterfaceSubClass != 0x00 ||
        itf_desc->bInterfaceProtocol != 0x00 || itf_desc->bNumEndpoints != 0) {
        return 0;
    }
    return sizeof(tusb_desc_interface_t);
}

static bool dbg_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    (void)rhport;
    (void)stage;
    (void)request;
    return false;
}

static bool dbg_xfer_cb(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    (void)rhport;
    (void)ep_addr;
    (void)result;
    (void)xferred_bytes;
    return false;
}

const usbd_class_driver_t debug_if_class_driver = {
    .name = "DEBUG",
    .init = dbg_init,
    .deinit = dbg_deinit,
    .reset = dbg_reset,
    .open = dbg_open,
    .control_xfer_cb = dbg_control_xfer_cb,
    .xfer_cb = dbg_xfer_cb,
    .xfer_isr = NULL,
    .sof = NULL,
};
