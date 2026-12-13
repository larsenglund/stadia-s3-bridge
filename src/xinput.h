// XInput (Xbox 360 wired, "XUSB10") device class for TinyUSB.
//
// One interface per player: class 0xFF / subclass 0x5D / protocol 0x01, one interrupt IN (20-byte
// input report) and one interrupt OUT (rumble / LED commands). Windows binds its built-in xusb22
// driver to it through the MS OS 2.0 compatible ID "XUSB10" (see usb_desc.c), so no driver install.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define XINPUT_MAX_PLAYERS 1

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

// Called on the TinyUSB task when the host sets rumble (0..255 per motor; left = big/low-frequency).
typedef void (*xinput_rumble_cb_t)(uint8_t player, uint8_t left, uint8_t right);
// Called on the TinyUSB task when the host sets the ring-LED pattern (XInput LED command 0..13).
typedef void (*xinput_led_cb_t)(uint8_t player, uint8_t pattern);

void xinput_set_callbacks(xinput_rumble_cb_t rumble, xinput_led_cb_t led);

// True once the host has configured this player's interface.
bool xinput_ready(uint8_t player);

// Queue an input report. Returns false if the player is not ready or the previous report is still
// in flight (the caller just sends the latest state next time).
bool xinput_send(uint8_t player, const xinput_gamepad_t *pad);
