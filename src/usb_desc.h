// USB descriptors for the bridge: four XInput player interfaces plus a zero-endpoint debug interface,
// and the BOS / MS OS 2.0 descriptors that make Windows bind xusb22 (players) and WinUSB (debug).
#pragma once

#include <stdint.h>

#include "tinyusb.h"

// Fills the descriptor part of the esp_tinyusb config. Call once before tinyusb_driver_install().
void usb_desc_fill(tinyusb_desc_config_t *desc);

// Interface number of the debug interface.
uint8_t usb_desc_debug_itf(void);
