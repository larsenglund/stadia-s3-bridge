// Stadia -> XInput. Layout in docs/stadia-hid.md; button bits as SDL's Stadia driver reads them
// (src/joystick/hidapi/SDL_hidapi_stadia.c, zlib licence). Offsets below are without the report ID.
//
//   0      hat: 0..7 = N, NE, E, SE, S, SW, W, NW; 8+ = centred
//   1      0x01 Capture, 0x02 Assistant, 0x10 Stadia, 0x20 Menu, 0x40 Options, 0x80 R3
//   2      0x01 L3, 0x02 RB, 0x04 LB, 0x08 Y, 0x10 X, 0x20 B, 0x40 A
//   3..6   LX, LY, RX, RY: 1..255, centre 128, +Y down
//   7, 8   left, right trigger 0..255

#include "stadia.h"

static int16_t stick(uint8_t v, bool invert)
{
    int d = (int)v - 128;   // -128..127; the pad sends 1..255, so -127..127
    if (d < -127) {
        d = -127;
    }
    int32_t out = d * 32767 / 127;
    return (int16_t)(invert ? -out : out);
}

bool stadia_to_xinput(const uint8_t *report, uint16_t len, bool has_report_id, xinput_gamepad_t *out)
{
    const uint8_t *p = report;
    if (has_report_id) {
        if (len < 1 || report[0] != 0x03) {
            return false;
        }
        p++;
        len--;
    }
    if (len < 9) {   // 9 bytes from the original firmware, 10 since the January 2021 update
        return false;
    }

    static const uint16_t hat_bits[8] = {
        XINPUT_DPAD_UP,
        XINPUT_DPAD_UP | XINPUT_DPAD_RIGHT,
        XINPUT_DPAD_RIGHT,
        XINPUT_DPAD_DOWN | XINPUT_DPAD_RIGHT,
        XINPUT_DPAD_DOWN,
        XINPUT_DPAD_DOWN | XINPUT_DPAD_LEFT,
        XINPUT_DPAD_LEFT,
        XINPUT_DPAD_UP | XINPUT_DPAD_LEFT,
    };
    uint16_t b = (p[0] & 0x0F) < 8 ? hat_bits[p[0] & 0x0F] : 0;

    if (p[1] & 0x10) b |= XINPUT_GUIDE;
    if (p[1] & 0x20) b |= XINPUT_START;
    if (p[1] & 0x40) b |= XINPUT_BACK;
    if (p[1] & 0x80) b |= XINPUT_RIGHT_THUMB;

    if (p[2] & 0x01) b |= XINPUT_LEFT_THUMB;
    if (p[2] & 0x02) b |= XINPUT_RIGHT_SHOULDER;
    if (p[2] & 0x04) b |= XINPUT_LEFT_SHOULDER;
    if (p[2] & 0x08) b |= XINPUT_Y;
    if (p[2] & 0x10) b |= XINPUT_X;
    if (p[2] & 0x20) b |= XINPUT_B;
    if (p[2] & 0x40) b |= XINPUT_A;

    out->buttons = b;
    out->lx = stick(p[3], false);
    out->ly = stick(p[4], true);
    out->rx = stick(p[5], false);
    out->ry = stick(p[6], true);
    out->left_trigger = p[7];
    out->right_trigger = p[8];
    return true;
}
