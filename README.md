# stadia-s3-bridge

ESP32-S3 firmware that hosts up to four **Google Stadia controllers** over Bluetooth LE and
presents them to a Windows PC over **USB** as game controllers, so the controllers work
without the PC's own Bluetooth stack, reconnect on their own, and keep rumble.

**Control page:** https://larsenglund.github.io/stadia-s3-bridge/ (Edge or Chrome, with the bridge plugged in).

See [PLAN.md](PLAN.md) for the design, milestones and open questions, and
[docs/stadia-hid.md](docs/stadia-hid.md) for the controller's report format.

## Hardware

- **Seeed XIAO ESP32S3** (ESP32-S3R8: BT 5 LE, 8 MB flash, 8 MB octal PSRAM), on the PC over its
  single USB-C port. Attach the U.FL antenna that ships with it — Bluetooth goes through it.
- 4× Google Stadia controllers already in Bluetooth mode, charged on a separate USB charger.

## Using it

- **Pair a pad:** hold Stadia + Y on the pad until its light flashes; it pairs with the bridge within a
  few seconds (light steady). New pads get players 1–4 in the order they pair, and each pad keeps its
  player number after that, saved in the bridge.
- **Every day:** press a pad's Stadia button; it reconnects in about 2 s. Pads switch themselves off
  after a while without input.
- **PC sleep:** the bridge lets the pads sleep; pressing a pad's Stadia button wakes the PC.
- **PC off:** the pads are let go after 10 s and the bridge stops looking for them.
- **Forget all pads:** hold the bridge's BOOT button for 5 s (the LED blinks fast while held, then goes
  off for a second). Then pair the pads again.
- **LED:** on while at least one pad is connected.
- **Battery:** Windows sees each pad's real battery level (from the pad's Battery Service).

## Web control page

`web/index.html` shows each pad (connected or asleep, battery, signal, last input) and lets you rumble or
forget a pad, switch pairing, forget all pads, read the bridge log and update the firmware. It talks to the
bridge over WebUSB and Web Serial, so it needs **Edge or Chrome** (not Firefox or Safari) and nothing
installed. GitHub Actions publishes it with the matching firmware to GitHub Pages on every push to main.

Local test: `pio run`, then `python tools/web_firmware.py`, then
`python -m http.server 8765 --directory web` and open http://localhost:8765 in Edge.
`tools/webtest/` runs the page's status parser and firmware update against a real bridge from Node.

## Troubleshooting

- **A gamepad test site shows no controllers:** browsers hide controllers from a page until a button is
  pressed on one while that tab is in front. If XInput sees the pads (`python tools/xinput_test.py`) but a
  browser still doesn't, restart that browser fully (`chrome://restart` / `edge://restart`). A Chrome that
  had been running in the background for weeks, from before the bridge was first plugged in, never showed
  the pads, while a freshly started Chrome or Edge showed all of them at once.
- **The bridge restarted by itself:** the page shows why next to "Up" (red for a crash, watchdog or power
  dip); `tools/bridge.py status` prints it too.

## Build & flash (PowerShell)

ESP-IDF 5.5.1 through PlatformIO (pioarduino 55.03.35). ESP-IDF refuses Git Bash, and the `pio` on
PATH is the wrong Python — always use the penv copy:

```powershell
$pio = "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe"
& $pio run                    # build
& $pio run --target upload    # flash: no port, no buttons
```

Flashing needs no buttons and no COM port. `tools/pio_upload.py` asks the running firmware, over its
USB debug interface, to hand the USB PHY back to the USB-Serial/JTAG block and reboot into ROM download
mode (`src/download_mode.c`). It then finds the ROM port by VID/PID and uploads there, and the board
resets back into the app. If the firmware is ever too broken to answer, hold **BOOT**, tap **RESET**,
release BOOT, and run the upload again.

After changing `sdkconfig.defaults`, delete the generated `sdkconfig.esp32s3` so it is rebuilt from it.

Host-side tools (`$b` saves typing):

```powershell
$b = @('run','--quiet','--python','3.11','--with','pyusb','--with','libusb-package','tools/bridge.py')
uv @b log --follow           # firmware log (ESP_LOG ring buffer over the debug interface)
uv @b connect 0xF            # receiver mode: show players 1-4 as connected (bitmask)
uv @b pattern 0xF            # test pattern on players 1-4; 0 = idle
uv @b pairing on|off          # accept new Stadia pads (on at boot) / only reconnect bonded ones
uv @b forget-all             # delete all pad bonds
uv @b reboot-download        # what the upload hook does
python tools/xinput_test.py                     # XInput slots 0-3 as games see them: type, battery, input
python tools/xinput_test.py --rumble 0 200 50   # rumble slot 0 for 1 s (left, right 0..255)
python tools/xinput_test.py --power-off 0       # Windows' "turn off controller" on slot 0
uv @b press 0xF              # players 1-4 hold A (no pad needed; `press 0` releases), e.g. to join a game
uv run --python 3.11 --with hidapi tools/hid_dump.py   # a Stadia pad over USB (18D1:9400)
```

The bridge is USB 303A:81F0. Each player is its own "Xbox 360 Controller for Windows", using Windows'
own xusb22 driver. By default (`src/bridge_config.h`) it behaves like an Xbox 360 wireless receiver:
a player shows up only while its pad is connected, Windows and Steam see its battery, and Windows can
turn a pad off. Wired mode (`BRIDGE_RECEIVER_MODE 0`) instead shows four wired Xbox 360 controllers
that always exist, without battery. There is also a "Stadia S3 Bridge" debug interface (WinUSB).

**Unity games in Steam (Bopl Battle and others):** if one press joins two players, turn Steam Input off
for that game: Steam → the game → Properties → Controller → "Disable Steam Input". With Steam Input on
for Xbox controllers, Unity sees every Xbox 360 wireless pad twice, once real and once as Steam's virtual
copy ([Unity bug ISXB-1615](https://issuetracker.unity3d.com/issues/multiple-devices-are-detected-when-using-a-singular-xbox-360-wireless-controller-with-steam-input-enabled));
a real Microsoft receiver does the same. Turning off Settings → Controller → "Enable Steam Input for
Xbox controllers" fixes it for every game at once. Windows caches the MS OS descriptor answer per VID/PID/bcdDevice, so
`src/usb_desc.c` bumps `BRIDGE_BCD_DEVICE` whenever the interface layout changes.

## Status

- **M0** toolchain ✅
- **M1** USB-OTG smoke test on the board (Arduino) ✅ — commit 85a21a5
- **M2** ESP-IDF skeleton ✅ — esp_tinyusb, button-free re-flash from our own firmware
- **M3** one XInput (Xbox 360) player ✅ — test pattern at ~250 Hz, rumble reaches the firmware
- **M4** four XInput players ✅ — wireless-receiver mode (slots appear/disappear, battery, power-off),
  wired mode as fallback, logs and re-flash over a zero-endpoint debug interface
- **M5** Bluetooth ✅ — a real Stadia pad pairs and bonds, and drives XInput player 1 with all buttons,
  sticks and triggers; rumble from Windows reaches the pad
- **M7** four pads (in progress) — all four paired, each with a fixed player number saved in the bridge;
  waking a sleeping pad reconnects it in about 2 s; rumble reaches each player
- PC sleep ✅ — pads are let go while the PC sleeps; pressing a pad's Stadia button wakes the PC and
  the pad reconnects
- **M8** battery level ✅, BOOT long-press forgets all pads, status LED
- Next: play a game in Steam with all four pads

Windows numbers XInput controllers in the order they connect (as with a real Xbox receiver); the
bridge's fixed player per pad only decides the order when pads come on together.
  The Stadia button is the Xbox Guide button, so it opens Xbox Game Bar or the Steam overlay, as on an
  Xbox pad (Windows Settings → Gaming → Xbox Game Bar can turn that off).

## Licence

MIT (see LICENSE). `web/vendor/esptool-js/` is esptool-js by Espressif (Apache-2.0), which bundles pako
(MIT); their licences are in that folder. Button bits follow SDL's Stadia driver (zlib licence), and the
Xbox 360 wireless-receiver messages follow published captures and the Linux xpad driver; no code from
them is included.
