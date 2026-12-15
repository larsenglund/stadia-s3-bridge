// Debug interface: a USB interface with zero endpoints (vendor class FF/00/00). Windows binds WinUSB
// to it through the MS OS 2.0 compatible ID "WINUSB"; tools/bridge.py talks to it with vendor control
// requests on EP0, so it costs none of the S3's scarce endpoints (all of them go to XInput players).
//
// Requests (bmRequestType vendor | interface, wIndex = debug interface number):
//   0x10 LOG_READ          IN   up to 1024 bytes of new log text (empty when nothing new)
//   0x11 REBOOT_DOWNLOAD   OUT  reboot into ROM download mode (button-free re-flash)
//   0x12 PATTERN           OUT  wValue bits 0-3 = players that run the test pattern, bits 4-7 = players that hold A
//   0x13 CONNECT           OUT  wValue = bitmask of players shown as connected (receiver mode)
//   0x14 PAIRING           OUT  wValue = 1: accept new pads, 0: only reconnect bonded ones
//   0x15 FORGET_ALL        OUT  delete all pad bonds and drop every pad
//   0x16 STATUS            IN   bridge_status_t (below): bridge and per-pad state, for the web page
//   0x17 RUMBLE_TEST       OUT  wValue = slot: short buzz on that pad, to find which pad is which
//   0x18 FORGET_PAD        OUT  wValue = slot: delete that pad's bond and player number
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
    DEBUG_REQ_STATUS = 0x16,
    DEBUG_REQ_RUMBLE_TEST = 0x17,
    DEBUG_REQ_FORGET_PAD = 0x18,
};

// STATUS reply, little-endian, packed. web/index.html and tools/bridge.py parse this; bump
// BRIDGE_STATUS_VERSION when the layout changes.
#define BRIDGE_STATUS_VERSION 1
#define BRIDGE_STATUS_SLOTS 4

typedef struct __attribute__((packed)) {
    uint8_t state;            // 0 free, 1 connecting, 2 securing, 3 setting up, 4 ready
    uint8_t flags;            // bit0 slot has an owner pad, bit1 turned off (waiting for it to sleep)
    uint8_t addr[6];          // pad address, MSB first as printed (owner's address if not connected)
    int8_t rssi;              // dBm, 0 = unknown
    uint8_t battery;          // percent, 0xFF = unknown
    uint16_t conn_itvl_us10;  // connection interval in units of 10 us (750 = 7.5 ms), 0 = none
    uint32_t input_age_ms;    // ms since the last input report, 0xFFFFFFFF = none
    char name[20];            // advertised name if seen this session, NUL-padded
} bridge_slot_status_t;

// bridge_status_t.reset_reason: our own codes, so the page needn't track ESP-IDF's enum.
enum {
    BRIDGE_RESET_UNKNOWN = 0,
    BRIDGE_RESET_POWER_ON = 1,   // plugged in, or the PC cut USB power
    BRIDGE_RESET_SOFTWARE = 2,   // the firmware restarted itself (e.g. after a firmware update)
    BRIDGE_RESET_CRASH = 3,      // panic / exception
    BRIDGE_RESET_WATCHDOG = 4,   // a task or interrupt hung
    BRIDGE_RESET_BROWNOUT = 5,   // supply voltage dropped
    BRIDGE_RESET_USB = 6,        // reset through the chip's USB serial/JTAG (e.g. by a flasher)
    BRIDGE_RESET_OTHER = 7,
};

typedef struct __attribute__((packed)) {
    uint8_t version;          // BRIDGE_STATUS_VERSION
    uint8_t slot_size;        // sizeof(bridge_slot_status_t)
    uint8_t slot_count;       // BRIDGE_STATUS_SLOTS
    uint8_t host;             // 0 PC active, 1 PC asleep, 2 no PC (as the bridge acts on it)
    uint8_t flags;            // bit0 pairing on, bit1 PC allows remote wakeup
    uint8_t reset_reason;     // why the bridge last started: BRIDGE_RESET_* (0 = firmware too old to say)
    uint8_t reserved[2];
    uint32_t uptime_ms;
    char firmware[24];        // build id, NUL-padded
    bridge_slot_status_t slot[BRIDGE_STATUS_SLOTS];
} bridge_status_t;

// Fills the STATUS reply; called on the TinyUSB task, so it must be quick and must not block.
typedef void (*debug_status_cb_t)(bridge_status_t *out);
void debug_if_set_status_cb(debug_status_cb_t cb);

// Called on the TinyUSB task for every OUT command above. Keep it short; defer real work.
typedef void (*debug_cmd_cb_t)(uint8_t request, uint16_t value);

// Starts capturing ESP_LOG output into the ring buffer (it still goes to UART0 as well).
void debug_if_init(uint8_t itf_num, debug_cmd_cb_t cmd_cb);

// Vendor control requests addressed to the debug interface. Returns false (stall) for anything else.
bool debug_if_vendor_request(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request);
