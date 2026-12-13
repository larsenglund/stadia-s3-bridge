// Debug interface: a USB interface with zero endpoints (vendor class FF/00/00). Windows binds WinUSB
// to it through the MS OS 2.0 compatible ID "WINUSB"; tools/bridge.py talks to it with vendor control
// requests on EP0, so it costs none of the S3's scarce endpoints (all of them go to XInput players).
//
// Requests (bmRequestType vendor | interface, wIndex = debug interface number):
//   0x10 LOG_READ          IN   up to 1024 bytes of new log text (empty when nothing new)
//   0x11 REBOOT_DOWNLOAD   OUT  reboot into ROM download mode (button-free re-flash)
//   0x12 PATTERN           OUT  wValue = bitmask of players that run the test pattern
//   0x13 CONNECT           OUT  wValue = bitmask of players shown as connected (receiver mode)
//   0x14 PAIRING           OUT  wValue = 1: accept new pads, 0: only reconnect bonded ones
//   0x15 FORGET_ALL        OUT  delete all pad bonds and drop every pad
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "tusb.h"

enum {
    DEBUG_REQ_LOG_READ = 0x10,
    DEBUG_REQ_REBOOT_DOWNLOAD = 0x11,
    DEBUG_REQ_PATTERN = 0x12,
    DEBUG_REQ_CONNECT = 0x13,
    DEBUG_REQ_PAIRING = 0x14,
    DEBUG_REQ_FORGET_ALL = 0x15,
};

// Called on the TinyUSB task for every OUT command above. Keep it short; defer real work.
typedef void (*debug_cmd_cb_t)(uint8_t request, uint16_t value);

// Starts capturing ESP_LOG output into the ring buffer (it still goes to UART0 as well).
void debug_if_init(uint8_t itf_num, debug_cmd_cb_t cmd_cb);

// Vendor control requests addressed to the debug interface. Returns false (stall) for anything else.
bool debug_if_vendor_request(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request);
