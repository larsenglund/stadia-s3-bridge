// Stadia controller input report -> XInput gamepad state.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "xinput.h"

// Parses input report 3. has_report_id: USB reports start with the ID byte 0x03, BLE notifications
// don't. Returns false if the report is too short or isn't report 3.
bool stadia_to_xinput(const uint8_t *report, uint16_t len, bool has_report_id, xinput_gamepad_t *out);
