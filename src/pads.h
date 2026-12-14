// Bluetooth LE side: a NimBLE central that finds Stadia controllers, pairs and bonds with them, and talks
// HID over GATT (HOGP) directly: discover the HID service, read the Report Map, subscribe to the input
// report, write the rumble output report. Up to PADS_MAX pads at once; pad slot i is player i for now.
//
// Why not esp_hidh (ESP-IDF's HID host)? On NimBLE it never starts pairing or encryption, ignores
// security events, and opens one device at a time from module-level state. HOGP needs an encrypted link,
// and the bridge must handle bonding and reconnects for four pads (M7), so the bridge does it itself.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define PADS_MAX 4

typedef struct {
    void (*connected)(uint8_t slot, bool connected);                    // pad ready / gone
    void (*input)(uint8_t slot, const uint8_t *report, uint16_t len);   // input report payload (no report ID)
    void (*battery)(uint8_t slot, uint8_t percent);                     // Battery Service level, 0..100
} pads_callbacks_t;

// Starts NimBLE (needs NVS initialised). Scanning for new pads starts once the stack is up.
void pads_init(const pads_callbacks_t *cb);

// Accept new (unbonded) pads while on. Bonded pads are always reconnected when they advertise.
void pads_set_pairing(bool on);

// Rumble, 0..255 per motor (strong = left/low-frequency). Safe from any task; does not block.
void pads_rumble(uint8_t slot, uint8_t strong, uint8_t weak);

// Drop the link to a pad. It will usually reconnect at once.
void pads_disconnect(uint8_t slot);

// Windows asked to turn the pad off: drop the link and don't reconnect while the pad keeps
// advertising; once it has gone quiet (asleep) and advertises again, it is welcome back.
void pads_power_off(uint8_t slot);

// What the PC is doing, as seen on USB.
typedef enum {
    PADS_HOST_ACTIVE,      // configured and awake: pads connect normally
    PADS_HOST_SUSPENDED,   // asleep: pads are let go; a pad that wakes up later reconnects (to wake the PC)
    PADS_HOST_ABSENT,      // off, unplugged or charger only: pads are let go and not taken back
} pads_host_t;
void pads_set_host(pads_host_t host);

// Housekeeping; call about once a second or more often from any task.
void pads_poll(void);

// Scan statistics since boot: advertising devices heard (any kind) and the strongest RSSI, to check
// the radio and antenna.
void pads_scan_stats(uint32_t *devices, int8_t *best_rssi);

// Whether new pads are accepted.
bool pads_pairing(void);

// Status of one slot for the debug interface's STATUS request. Quick; safe from any task.
#include "debug_if.h"
void pads_get_status(uint8_t slot, bridge_slot_status_t *out);

// Delete one slot's pad: drop the link, its bond and its player number. Not from the TinyUSB task.
void pads_forget(uint8_t slot);

// Delete all bonds and drop every link.
void pads_forget_all(void);
