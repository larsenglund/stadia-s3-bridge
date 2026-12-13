# stadia-s3-bridge

ESP32-S3 firmware that hosts up to four **Google Stadia controllers** over Bluetooth LE and
presents them to a Windows PC over **USB** as game controllers — so the controllers work
without the PC's own Bluetooth stack, reconnect on their own, and (eventually) keep rumble.

See [PLAN.md](PLAN.md) for the full design, milestones and open questions.

## Hardware

- ESP32-S3 (BT 5 LE, 8 MB flash, 8 MB quad PSRAM), connected over its native USB port.
- 4× Google Stadia controllers already in Bluetooth mode.

## Build & flash (PowerShell)

PlatformIO via pioarduino. The `pio` on PATH is the wrong Python — always use the penv copy:

```powershell
$pio = "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe"
& $pio run                      # build
& $pio run --target upload      # flash (board on COM3 for the first flash)
& $pio device monitor           # serial log over the native USB CDC
```

Once the firmware runs, the native USB is in OTG/TinyUSB mode and esptool's normal reset does not
work. `platformio.ini` uses the **1200 bps touch** instead: PlatformIO opens the firmware's CDC port
(COM4 here) at 1200 baud, the board reboots into ROM download mode (USB-Serial/JTAG, COM3 here),
gets flashed, and resets back into the app. Upload with `--upload-port <CDC port>`. If the firmware
is ever too broken to answer, hold **BOOT**, tap **RESET**, release BOOT, and flash on the JTAG port.

Host-side tools:

```powershell
uv run --python 3.11 --with hidapi tools/hid_dump.py                          # Stadia pad (18D1:9400)
uv run --python 3.11 --with hidapi tools/hid_dump.py --vid 303a --pid 1001    # the bridge
```

## Status

- **M0** toolchain ✅ — pioarduino 55.03.35 pinned (penv Core 6.1.18 must not be upgraded).
- **M1** hardware smoke test ✅ — Arduino USB-HID test pattern: Windows sees a HID game controller
  plus a CDC log port, the stick sweep shows in the reports, re-flash needs no buttons.
- Next: **M2** — move to ESP-IDF (see PLAN.md for why).
