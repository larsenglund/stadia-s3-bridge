# stadia-s3-bridge — PLAN

Rewritten 2026-12-13 after checking the first plan's assumptions against the installed
toolchain, Windows, and a real Stadia controller. What changed and why is at the end.

## Goal

Four Google Stadia controllers (already in Bluetooth mode) used wirelessly with Steam on
the Windows PC, with no PC Bluetooth and no flaky USB cables to the controllers:

- An ESP32-S3 on the PC's USB is the only receiver. Controllers pair with it once.
- After the PC has been off, pressing the Stadia button on a controller reconnects it.
  Nothing can wake a controller that has powered itself off, so one press is the floor.
- Every controller shows up in Windows as a normal game controller, with rumble.
- Controllers are charged on a separate USB charger, not through the PC.

Not in scope: changing the controllers' own firmware (needs an irreversible secure-boot unlock
per controller, see research in the session notes) or a custom radio protocol (only useful on
top of that firmware work). The bridge gets the goal without touching the controllers.

## Verified facts this plan rests on

| Fact | How it was checked |
|---|---|
| Board: ESP32-S3 rev v0.1, BT 5 LE, 8 MB quad flash, 8 MB quad PSRAM, native USB on COM3 | esptool 5.7 `flash-id` |
| The stock Arduino core for the S3 caps NimBLE at **3** connections (`CONFIG_BT_NIMBLE_MAX_CONNECTIONS 3`) and compiles TinyUSB with **one** HID and **one** vendor interface | sdkconfig.h and tusb_config.h in framework-arduinoespressif32-libs 3.3.5 |
| `bluepad32-arduino` is only for Arduino NINA co-processor boards, not ESP32 | its README |
| ESP-IDF 5.5.1 (what pioarduino 55.03.35 ships) has a NimBLE HID host (`esp_hid/src/nimble_hidh.c`) | esp-idf repo at tag v5.5.1 |
| Windows binds its built-in XInput driver (xusb22) to compatible IDs `USB\MS_COMP_XUSB10` (wired) and `USB\MS_COMP_XUSB20` (wireless receiver), not only to Microsoft's VID/PID | C:\Windows\INF\xusb22.inf |
| Stadia input report 3 and rumble output report 5 layout | real controller over USB, see [docs/stadia-hid.md](docs/stadia-hid.md) |
| pioarduino 55.03.35 + PlatformIO Core 6.1.18 build for this board | M0 build |
| The board def for `esp32-s3-devkitc-1` forces `ARDUINO_USB_MODE=1`, conflicting with our `=0` | board JSON; fixed in platformio.ini |

## Architecture

```
 Stadia pad ×4 ──BLE (HOGP)──▶ ESP32-S3 ───────────────────────────────▶ USB ──▶ Windows / Steam
                               ├ BLE side: NimBLE + esp_hidh (HID host)
                               │   bonding in NVS, auto-reconnect, rumble out
                               ├ Core: 4 player slots, pad ↔ slot mapping,
                               │   neutral state on disconnect, idle / suspend policy
                               └ USB side: TinyUSB, custom XInput class driver,
                                   one XInput interface per slot (MS OS compat ID)
```

### Decision 1: ESP-IDF, not Arduino

The Arduino core's compiled-in limits (3 BLE connections, one HID and one vendor USB interface)
rule out four pads with rumble. ESP-IDF through PlatformIO (`framework = espidf`, pioarduino
55.03.35 → ESP-IDF 5.5.1) lets us set NimBLE's connection count, TinyUSB's interfaces and our own
USB class driver. Same `pio.exe`, built from PowerShell.

### Decision 2: BLE host = ESP-IDF NimBLE + esp_hidh

ESP-IDF's own HID host handles the HID-over-GATT client work (discovery, report map, notifications,
output reports). Permissive licence. Fallback if it misbehaves with the Stadia: Bluepad32 on ESP-IDF
(known Stadia support incl. rumble; built on BTstack, which is free for non-commercial use only).

### Decision 3: USB identity = XInput (Xbox 360), one interface per player

- Works in Steam and in every Windows game, with rumble, using Windows' own driver.
- Our own VID/PID; each player interface carries an MS OS 1.0 compatible ID so xusb22 binds to it.
- Preferred: **wireless-receiver mode (`XUSB20`)**. The receiver protocol has per-slot
  connect/disconnect messages and battery level, so a pad that is off simply isn't there.
- Fallback: **wired mode (`XUSB10`)** ×4. All four controllers always exist in Windows; absent
  pads report neutral.
- Rejected: generic HID (no rumble in Steam), impersonating a wired Stadia (needs Google's VID/PID,
  only Steam/SDL would get rumble).

### USB endpoint budget (the real limit)

The S3's USB-OTG block has only a handful of endpoints besides EP0 (ESP-IDF docs: 6 = 5 IN/OUT + 1 IN;
TinyUSB reports point to about 4 usable IN endpoints). Each XInput player needs one interrupt IN and
one interrupt OUT, and a CDC serial port needs two more IN. So:

- Development builds: 1–2 XInput players + CDC serial for logs.
- Four-player build: four XInput interfaces and **no CDC**; logs go to UART0 (the board's second
  "UART" USB port, if it has one) or are dropped.
- Verify the real limit on this chip early (M4), before building the BLE side around it.

### Developer loop without buttons

A "reboot into download mode" hook (CDC 1200-baud touch, later a vendor control request) so the
board can be re-flashed without pressing BOOT/RESET. Host test tools in `tools/`:
`hid_dump.py` (HID descriptors and reports) and `xinput_test.py` (XInputGetState / XInputSetState
through `xinput1_4.dll`) so USB behaviour is checked by script, not by eye.

## Milestones

Ordered by risk. The USB side is proven before any controller is involved, since it is the least
certain part and can be tested without anyone pressing buttons.

- [x] **M0 — Toolchain.** PlatformIO project builds for this board (pioarduino 55.03.35 pinned
  because the penv's Core 6.1.18 must not be upgraded).
- [ ] **M1 — Hardware smoke test (Arduino).** Flash the existing USB-HID test pattern. Confirms native
  USB-OTG works on this rev v0.1 chip and how re-flashing behaves. *Done when:* the PC sees a
  `303A` HID gamepad with moving axes (`tools/hid_dump.py`).
- [ ] **M2 — ESP-IDF skeleton.** `framework = espidf`, esp_tinyusb, CDC log, reboot-to-download hook.
  *Done when:* logs over CDC and a re-flash needs no buttons.
- [ ] **M3 — One XInput player.** Custom TinyUSB XInput class driver, wired protocol, MS OS compat ID,
  test pattern. *Done when:* Windows lists an Xbox 360 controller, `xinput_test.py` reads the pattern
  and the firmware logs the rumble values the script sends.
- [ ] **M4 — Four XInput players.** Try receiver mode (`XUSB20`, per-slot connect/disconnect, battery),
  fall back to wired ×4. Measure the endpoint limit. *Done when:* four slots appear/disappear on command
  and each takes rumble.
- [ ] **M5 — BLE: one pad.** NimBLE + esp_hidh: pair and bond one Stadia, log its Report Map
  (compare with docs/stadia-hid.md) and reports, send rumble. *Lars:* hold Stadia + Y to pair.
- [ ] **M6 — Bridge one pad.** Stadia → XInput slot, rumble back, neutral on disconnect.
  *Done when:* a game in Steam plays and rumbles with one pad.
- [ ] **M7 — Four pads and power behaviour.** Raise NimBLE connections to 4+, stable pad ↔ slot mapping,
  auto-reconnect of bonded pads, idle disconnect (pad powers itself down), PC sleep/off handling,
  connection-interval tuning, latency check with all four.
- [ ] **M8 — Polish.** Pairing UX (accept new pads; long-press BOOT = forget all), status LED,
  battery level, README, enclosure if wanted.

## Risks and open questions

- **Endpoint budget** may cap players with rumble below four. Mitigation: measure in M4; worst case
  a second S3 (both boards are cheap).
- **XUSB20 without the receiver's headset interfaces** may not bind. Fallback XUSB10.
- **Windows caches MS OS descriptor answers** per VID/PID/bcdDevice: bump bcdDevice whenever
  descriptors change, or clear `usbflags` in the registry.
- **Stadia BLE quirks** (RPA addresses, security level, connection parameters) unknown until M5.
- **Rev v0.1 silicon** has USB-OTG errata; M1 is there to catch problems early.
- **Logs in the four-player build** need UART0: which S3 board is this, and does it have a second
  USB port?
- Physical button ↔ bit mapping of report 3 still to confirm (press each button with the dump tool).

## What changed from the first plan

- The first plan named `bluepad32-arduino` for BLE input. That library is for NINA co-processor
  boards and cannot run on an ESP32-S3; full Bluepad32 on ESP32 also needs a different BT stack
  than the stock Arduino core.
- It assumed the Arduino core could carry four pads and four USB players. The compiled-in limits
  (3 BLE connections, 1 HID + 1 vendor interface) make that impossible, so the firmware moves to ESP-IDF.
- It treated XInput as "hard, needs Xbox security auth". Security auth only matters to an Xbox 360
  console; on Windows, xusb22 binds by compatible ID, so XInput is the main path, not a stretch goal.
- It ordered BLE before USB. USB is now first because it is riskier and testable without controllers.
- It stated an AMD USB-dropout cause for today's flakiness as fact; that is only a possibility
  (BIOS P1.60 from 2019), not verified.
- The board definition's `ARDUINO_USB_MODE=1` silently conflicted with our `=0`; fixed.
