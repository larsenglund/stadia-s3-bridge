#pragma once

// Reboot the ESP32-S3 into ROM download mode over USB, without pressing BOOT.
//
// The firmware drives the native USB as USB-OTG (TinyUSB). The ROM bootloader only speaks over the
// USB-Serial/JTAG block, so before restarting we stop OTG, hand the PHY back to USB-Serial/JTAG, force
// the host to re-enumerate, then restart with the "force download boot" flag set.
//
// Must not be called from the TinyUSB task (it uninstalls the TinyUSB driver). Never returns.
void download_mode_reboot(void);
