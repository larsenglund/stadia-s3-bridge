// XInput (Xbox 360) device class for TinyUSB, wired or wireless-receiver flavour (bridge_config.h).
//
// One interface per player: class 0xFF / subclass 0x5D / protocol 0x01 (wired) or 0x81 (receiver),
// one interrupt IN and one interrupt OUT. Windows binds its built-in xusb22 driver to it through the
// MS OS 2.0 compatible ID XUSB10 / XUSB20 (see usb_desc.c), so there is no driver to install.
//
// Wired:    IN  20-byte report 00 14 <buttons:2> <LT> <RT> <LX LY RX RY: int16 LE> 00*6
//           OUT rumble 00 08 00 <left> <right> 00 00 00, LED 01 03 <pattern>
// Receiver: IN  presence 08 80 (connected) / 08 00 (gone); input 00 01 00 F0 + the wired report with
//               length byte 0x13, 29 bytes in all
//           OUT rumble 00 01 0F C0 00 <left> <right> ..., LED 00 00 08 <0x40+pattern> ...,
//               presence inquiry 08 00 0F C0 ..., power off 00 00 08 C0 ... (12 bytes each)
//           After 08 80 the pad sends an announce 00 0f 00 f0 f0 cc <serial:7> ... (29 bytes; byte 25 =
//           XInput subtype | 0x80 for force feedback) and a battery status 00 00 00 13 <level>. Without the
//           announce, xusb22 keeps the slot "not connected".
// (Receiver formats from the Linux xpad driver, libxenon's usbctrl.c captures, and a real receiver capture
// in github.com/sub0x00001/octet issue #10; the subtype byte was found by experiment against xusb22.)
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "bridge_config.h"

#define XINPUT_MAX_PLAYERS 4

// Receiver mode: the empty interface after each player, where a real receiver has the pad's headset
// interface (class FF/5D, protocol 0x82, here with no endpoints). xinput.c claims it; see usb_desc.c.
#define XINPUT_PLACEHOLDER_PROTOCOL 0x82

// wButtons bits, as in XINPUT_GAMEPAD.
enum {
    XINPUT_DPAD_UP = 0x0001,
    XINPUT_DPAD_DOWN = 0x0002,
    XINPUT_DPAD_LEFT = 0x0004,
    XINPUT_DPAD_RIGHT = 0x0008,
    XINPUT_START = 0x0010,
    XINPUT_BACK = 0x0020,
    XINPUT_LEFT_THUMB = 0x0040,
    XINPUT_RIGHT_THUMB = 0x0080,
    XINPUT_LEFT_SHOULDER = 0x0100,
    XINPUT_RIGHT_SHOULDER = 0x0200,
    XINPUT_GUIDE = 0x0400,
    XINPUT_A = 0x1000,
    XINPUT_B = 0x2000,
    XINPUT_X = 0x4000,
    XINPUT_Y = 0x8000,
};

typedef struct {
    uint16_t buttons;
    uint8_t left_trigger, right_trigger;   // 0..255
    int16_t lx, ly, rx, ry;                // -32768..32767, +Y is up
} xinput_gamepad_t;

// Callbacks run on the TinyUSB task: keep them short.
typedef struct {
    void (*rumble)(uint8_t player, uint8_t left, uint8_t right);   // 0..255; left = big, low-frequency motor
    void (*led)(uint8_t player, uint8_t pattern);                  // XInput ring-LED pattern 0..15
    void (*power_off)(uint8_t player);                             // receiver mode: host asks to turn the pad off
} xinput_callbacks_t;

void xinput_set_callbacks(const xinput_callbacks_t *cb);

// True once the host has configured this player's interface.
bool xinput_ready(uint8_t player);

// Receiver mode: whether a pad is connected on this slot. Wired mode: ignored (always present).
void xinput_set_connected(uint8_t player, bool connected);

// Receiver mode: battery level 0..255 (SDL reads it linearly as 0..100 %). Sent in the announce and
// again whenever it changes. Until set, a real pad's "nearly full" value is used.
void xinput_set_battery(uint8_t player, uint8_t level);

// Call often from the main loop: sends pending presence packets (receiver mode).
void xinput_poll(void);

// Queue an input report. Returns false if the player isn't ready/connected or the previous report is
// still in flight (the caller just sends the latest state next time).
bool xinput_send(uint8_t player, const xinput_gamepad_t *pad);
