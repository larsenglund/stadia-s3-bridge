# stadia-s3-bridge

ESP32-S3 firmware that hosts up to four **Google Stadia controllers** over Bluetooth LE and
presents them to a Windows PC over **USB** as game controllers, so the controllers work
without the PC's own Bluetooth stack, reconnect on their own, and keep rumble.

See [PLAN.md](PLAN.md) for the design, milestones and open questions, and
[docs/stadia-hid.md](docs/stadia-hid.md) for the controller's report format.

## Hardware

- **Seeed XIAO ESP32S3** (ESP32-S3R8: BT 5 LE, 8 MB flash, 8 MB octal PSRAM), on the PC over its
  single USB-C port. Attach the U.FL antenna that ships with it — Bluetooth goes through it.
- 4× Google Stadia controllers already in Bluetooth mode, charged on a separate USB charger.

## Build & flash (PowerShell)

ESP-IDF 5.5.1 through PlatformIO (pioarduino 55.03.35). ESP-IDF refuses Git Bash, and the `pio` on
PATH is the wrong Python — always use the penv copy:

```powershell
$pio = "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe"
& $pio run                                              # build
& $pio run --target upload --upload-port COM7           # flash: COM7 = the firmware's "Bridge log" port
& $pio device monitor --port COM7                       # log
```

Flashing needs no buttons. PlatformIO opens the firmware's CDC port at 1200 baud; the firmware hands the
USB PHY back to the USB-Serial/JTAG block and reboots into ROM download mode (`src/download_mode.c`),
the board reappears on its JTAG port (COM3 here), gets flashed, and resets back into the app. COM numbers
are this PC's; check Device Manager on another machine. If the firmware is ever too broken to answer,
hold **BOOT**, tap **RESET**, release BOOT, and flash on the JTAG port.

After changing `sdkconfig.defaults`, delete the generated `sdkconfig.esp32s3` so it is rebuilt from it.

Host-side tools:

```powershell
uv run --python 3.11 --with hidapi tools/hid_dump.py                          # Stadia pad (18D1:9400)
python tools/xinput_test.py                     # XInput slots 0-3 as games see them (state changes, 5 s)
python tools/xinput_test.py --rumble 0 200 50   # rumble slot 0 for 1 s (left, right 0..255)
```

The bridge is USB 303A:81F0: one "Xbox 360 Controller for Windows" per player (Windows' own driver,
bound through an MS OS 2.0 compatible ID) plus the "Bridge log" serial port. Windows caches the MS OS
descriptor answer per VID/PID/bcdDevice, so `src/usb_desc.c` bumps `BRIDGE_BCD_DEVICE` when the
interface layout changes.

## Status

- **M0** toolchain ✅
- **M1** USB-OTG smoke test on the board (Arduino) ✅ — commit 85a21a5
- **M2** ESP-IDF skeleton ✅ — esp_tinyusb CDC log port, button-free re-flash from our own firmware
- **M3** one XInput (Xbox 360) player ✅ — test pattern at ~250 Hz, rumble reaches the firmware
- Next: **M4** — four players (try the wireless-receiver mode `XUSB20`, fall back to wired ×4).
