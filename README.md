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
& $pio run --target upload --upload-port COM5           # flash: COM5 = the firmware's "Bridge log" port
& $pio device monitor --port COM5                       # log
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
uv run --python 3.11 --with hidapi tools/hid_dump.py --vid 303a --pid 4001    # the bridge
```

## Status

- **M0** toolchain ✅
- **M1** USB-OTG smoke test on the board (Arduino) ✅ — commit 85a21a5
- **M2** ESP-IDF skeleton ✅ — esp_tinyusb CDC log port, button-free re-flash from our own firmware
- Next: **M3** — one XInput (Xbox 360) player with a test pattern and rumble.
