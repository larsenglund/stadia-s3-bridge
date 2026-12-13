// USB descriptors for the bridge: XInput player interface(s) + one CDC-ACM log port, plus the
// BOS / MS OS 2.0 descriptors that make Windows bind xusb22 to the XInput interfaces.
#pragma once

#include "tinyusb.h"

// Fills the descriptor part of the esp_tinyusb config. Call once before tinyusb_driver_install().
void usb_desc_fill(tinyusb_desc_config_t *desc);
