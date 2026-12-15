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
| Board: **Seeed XIAO ESP32S3** — ESP32-S3R8 rev v0.1 (8 MB *octal* PSRAM in package), 8 MB quad flash, BT 5 LE, one USB-C port (native USB), BOOT + RESET buttons, user LED GPIO21 (active low), U.FL antenna | esptool 5.7 `flash-id` + Lars; PlatformIO board `seeed_xiao_esp32s3` |
| Native USB-OTG works on this rev v0.1 chip; re-flash without buttons works from both the Arduino core and our ESP-IDF firmware (1200-baud touch → PHY back to USB-Serial/JTAG → ROM download mode) | M1 and M2 on the board |
| The stock Arduino core for the S3 caps NimBLE at **3** connections (`CONFIG_BT_NIMBLE_MAX_CONNECTIONS 3`) and compiles TinyUSB with **one** HID and **one** vendor interface | sdkconfig.h and tusb_config.h in framework-arduinoespressif32-libs 3.3.5 |
| `bluepad32-arduino` is only for Arduino NINA co-processor boards, not ESP32 | its README |
| ESP-IDF 5.5.1 (what pioarduino 55.03.35 ships) has a NimBLE HID host (`esp_hid/src/nimble_hidh.c`) | esp-idf repo at tag v5.5.1 |
| Windows binds its built-in XInput driver (xusb22) to compatible IDs `USB\MS_COMP_XUSB10` (wired) and `USB\MS_COMP_XUSB20` (wireless receiver), not only to Microsoft's VID/PID | C:\Windows\INF\xusb22.inf |
| An **MS OS 2.0** compatible ID (BOS platform capability, `bcdUSB` 0x0210) is enough: our 303A:81F0 interface comes up as "Xbox 360 Controller for Windows" (class XnaComposite) with no driver install, XInput slot 0, rumble round-trips. MS OS 1.0 (string 0xEE) isn't possible anyway: esp_tinyusb serves only string indices 0–7 | M3 on the board, `tools/xinput_test.py` |
| Stadia input report 3 and rumble output report 5 layout | real controller over USB, see [docs/stadia-hid.md](docs/stadia-hid.md) |
| pioarduino 55.03.35 + PlatformIO Core 6.1.18 build for this board | M0 build |
| (M1, Arduino) The board def for `esp32-s3-devkitc-1` forced `ARDUINO_USB_MODE=1`, conflicting with our `=0` | board JSON; fixed in M1's platformio.ini (history only now) |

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

### Decision 2: BLE host = ESP-IDF NimBLE + our own small HID-over-GATT client

The first plan was ESP-IDF's HID host (`esp_hidh`). Reading its NimBLE back end
(`components/esp_hid/src/nimble_hidh.c`, M5) changed that: it never starts pairing or encryption,
ignores security events, and opens one device at a time from module-level state. HID over GATT needs an
encrypted link, and the bridge has to own bonding and reconnects for four pads anyway. So `src/pads.c`
talks to the pads directly:
- connect, pair and bond ("just works", identity keys exchanged), and keep bonds in NVS;
- discover the HID service, read the Report Map (logged), and match reports by their Report Reference;
- subscribe to input report 3 and write output report 5 for rumble.

The report format is known (docs/stadia-hid.md, SDL), so no generic report-map parser is needed.
Fallback if NimBLE misbehaves with the Stadia: Bluepad32 on ESP-IDF, which has known Stadia support
including rumble. It's built on BTstack, which is free for non-commercial use only.

### Decision 3: USB identity = XInput (Xbox 360), one interface per player

- Works in Steam and in every Windows game, with rumble, using Windows' own driver.
- Our own VID/PID; each player interface gets an MS OS 2.0 function subset with a compatible ID so
  xusb22 binds to it (the first plan said MS OS 1.0; 2.0 is what works with esp_tinyusb, see facts).
- **Chosen: wireless-receiver mode (`XUSB20`)**, `BRIDGE_RECEIVER_MODE 1` in `src/bridge_config.h`
  (M4; wired was the default for one day, 2026-12-15/16, see below). A slot exists in Windows only while
  its pad is connected, XInput slots are handed out in connect order like real wireless pads, battery
  level is reported, and Windows' "turn off controller" reaches the firmware as a power-off for that pad.
  xusb22 names each pad 045E:02A1 (Xbox 360 Wireless Controller) whatever our VID/PID is, so Steam
  treats them as Xbox pads; Unity games need Steam Input off (below).
- The alternative: **wired mode (`XUSB10`)** ×4, `BRIDGE_RECEIVER_MODE 0`. All four controllers always
  exist in Windows; absent pads report neutral; no battery. Windows names them by our VID/PID (Steam
  lists "XInput Controller #1-4", type 303a 81f0), so Steam's Xbox handling leaves them alone.
- Rejected: generic HID (no rumble in Steam), impersonating a wired Stadia (needs Google's VID/PID,
  only Steam/SDL would get rumble).

### USB endpoint budget (the real limit)

The S3's USB-OTG block has 5 IN endpoints including EP0. Each XInput player needs one interrupt IN
and one interrupt OUT, and a CDC serial port needs two more IN. Measured in M4: four players
(IN 0x81–0x84, OUT 0x01–0x04) fit exactly, so there is **no CDC port**. The XIAO has only one USB-C
port, so logs and commands go through a **debug interface with zero endpoints** (`src/debug_if.c`):
Windows binds WinUSB to it through the MS OS 2.0 descriptor (compatible ID `WINUSB` plus a
DeviceInterfaceGUIDs property), and `tools/bridge.py` reads a 16 KB log ring buffer and sends commands
(reboot to download, test pattern, presence) as vendor control requests on EP0. Fallback if USB is
dead: UART0 on the XIAO's D6 (GPIO43, TX) / D7 (GPIO44, RX) pads, where ESP_LOG also goes.

### Board specifics (XIAO ESP32S3)

- **Antenna:** Bluetooth goes through the U.FL connector. The small external antenna that ships with
  the board must be attached; without it range is a few centimetres.
- **BOOT button (GPIO0)**: pairing UX (e.g. long press = forget all pads). **User LED (GPIO21)**: status.
- USB serial-number string is the chip's MAC (done in M3), so Windows keeps the same device instance
  and COM port across re-flashes.

### Developer loop without buttons

`pio run -t upload` needs no port and no buttons: `tools/pio_upload.py` (a PlatformIO pre-upload
hook) asks the firmware over the debug interface to reboot into ROM download mode, finds the ROM port
by VID/PID (303A:1001) and uploads there. Host test tools in `tools/`: `bridge.py` (log, pattern,
connect, reboot-download), `xinput_test.py` (XInput state, capabilities, battery, rumble, power-off
through `xinput1_4.dll`, the API games use) and `hid_dump.py` (HID descriptors and reports), so USB
behaviour is checked by script, not by eye.

## Milestones

Ordered by risk. The USB side is proven before any controller is involved, since it is the least
certain part and can be tested without anyone pressing buttons.

- [x] **M0 — Toolchain.** PlatformIO project builds for this board (pioarduino 55.03.35 pinned
  because the penv's Core 6.1.18 must not be upgraded).
- [x] **M1 — Hardware smoke test (Arduino).** Flash the existing USB-HID test pattern. Confirms native
  USB-OTG works on this rev v0.1 chip and how re-flashing behaves. *Done when:* the PC sees a
  `303A` HID gamepad with moving axes (`tools/hid_dump.py`). ✅ commit 85a21a5.
- [x] **M2 — ESP-IDF skeleton.** `framework = espidf`, esp_tinyusb 2.4.0, CDC log, reboot-to-download hook
  (`src/download_mode.c`). *Done when:* logs over CDC and a re-flash needs no buttons. ✅ Verified:
  heartbeat log on the CDC port, `pio run -t upload --upload-port <CDC>` re-flashes without buttons.
- [x] **M3 — One XInput player.** Custom TinyUSB XInput class driver, wired protocol, MS OS compat ID,
  test pattern. *Done when:* Windows lists an Xbox 360 controller, `xinput_test.py` reads the pattern
  and the firmware logs the rumble values the script sends. ✅ Verified: "Xbox 360 Controller for
  Windows", XInput slot 0 reads the pattern at ~250 reports/s, rumble 200/50 and 0/0 arrive in the
  log, and the button-free re-flash still works with the composite device.
- [x] **M4 — Four XInput players.** Try receiver mode (`XUSB20`, per-slot connect/disconnect, battery),
  fall back to wired ×4. Measure the endpoint limit. *Done when:* four slots appear/disappear on command
  and each takes rumble. ✅ Both modes verified; receiver mode chosen. Four players + the zero-endpoint
  debug interface fit the endpoint budget. In receiver mode XInput reports four gamepads (subtype 1,
  flags FFB | wireless | voice | PMD), slots appear and disappear with `bridge.py connect`, rumble
  reaches each player, and XInputPowerOffController on a slot reaches the firmware as a power-off.
- [x] **M5 — BLE: one pad.** NimBLE + our own HID-over-GATT client (Decision 2): pair and bond one
  Stadia, log its Report Map (compare with docs/stadia-hid.md) and reports, send rumble.
  *Lars:* hold Stadia + Y to pair. Built so far: central with scan → connect → encrypt/bond → HID
  discovery → subscribe to report 3 → rumble via report 5, bonds in NVS, `bridge.py pairing/forget-all`.
  The scan works on the board (45 devices heard in 15 s, so the radio and antenna path are fine).
  M6's bridging (pad slot i → player i, presence follows the link, rumble forwarded) is already
  wired in, so the pairing test covers M5 and most of M6.
  ✅ A real pad (`StadiaWJXS-ac37`) paired and bonded on the first try, its Report Map matches USB,
  every button, stick and trigger reached Windows as player 1, and rumble from Windows reached the pad.
  Fix needed on the way: the pad's name is in the scan response and the HID UUID isn't advertised at
  all, so adverts and scan responses are merged per address and the controller's duplicate filter is
  off (it dropped the scan response). Details in docs/stadia-hid.md.
- [x] **M6 — Bridge one pad.** Stadia → XInput slot, rumble back, neutral on disconnect.
  *Done when:* a game in Steam plays and rumbles with one pad.
- [ ] **M7 — Four pads and power behaviour.** Raise NimBLE connections to 4+, stable pad ↔ slot mapping,
  auto-reconnect of bonded pads, idle disconnect (pad powers itself down), PC sleep/off handling,
  connection-interval tuning, latency check with all four.
  Progress: all four pads paired and connected at once (XInput shows four gamepads, rumble reaches
  each player); fixed player per pad in NVS; bonded pads reconnect ~1–2 s after waking or after a
  bridge reboot; the scan restarts when it ends by itself (it did, reason 29 = preempted, while a pad
  was being set up). After losing the link a pad advertises ~97 s, then sleeps.
  PC sleep ✅ (tested once): 5 s after USB suspends the pads are let go and sleep; pressing a pad's
  Stadia button 3 minutes later reconnected it in 1.7 s, the bridge sent USB remote wakeup, and the
  PC woke (USB resumed 3.4 s later). Windows arms "Stadia S3 Bridge" for wake by default.
  Still to do: measure the pads' own idle timeout (pads 1–3 slept after ~10 min idle while connected),
  PC fully off with USB power on, interval tuning, latency, a game in Steam with four players.
- [ ] **M8 — Polish.** Pairing UX (accept new pads; long-press BOOT = forget all), status LED,
  battery level, README, enclosure if wanted.
  Done so far: battery level from the pad's Battery Service, BOOT held 5 s forgets all pads, LED on
  while a pad is connected, README "Using it".
- [ ] **M9 — Web control page (WebUSB).** Approved 2026-12-14 (web page instead of a tray app; GitHub
  Pages). Built and tested against the real bridge from Node (status, firmware update and repair);
  still to test in Edge itself, and to publish. See the M9 section below.

## M9 — Web control page

**Why a web page.** Lars will use the bridge on another PC and wants per-pad status and setup without
installing anything. A tray app was considered. Storing the app on the bridge would need a USB-drive
mode, but the four players use all the S3's USB endpoints, so that would need a setup mode entered at
plug-in. Lars chose a web page instead.

**Nothing to install on a new PC.** Plugging the bridge in should be the whole setup:
- the Xbox 360 driver (xusb22) and WinUSB load from the bridge's own MS OS 2.0 descriptors;
- remote wakeup comes from the descriptors too (`SystemWakeEnabled`);
- pad bonds and player numbers live in the bridge.

The page is for status and management, not installation.

**Browsers.** WebUSB and Web Serial work in Chromium browsers: Edge (79+), Chrome, Opera. They don't
work in Firefox or Safari. The debug interface already uses WinUSB with a vendor class (0xFF), which
WebUSB can open. Only one program can hold it at a time, so `tools/bridge.py` and the page can't be
connected at once. WebUSB needs a secure context, so the page is served over HTTPS (or opened from
localhost).

**Firmware (debug interface, new requests):**
- `0x16 STATUS` (IN): one versioned binary struct with:
  - firmware version, PC state (active / suspended / absent), pairing on/off, remote wakeup allowed;
  - per slot: state (free / connecting / ready / turned off), address, name, battery %, RSSI
    (`ble_gap_conn_rssi`), connection interval, ms since last input, owner set.
- `0x17 RUMBLE_TEST` (OUT, wValue = slot): short buzz to find which pad is which.
- `0x18 FORGET_PAD` (OUT, wValue = slot): delete one pad's bond and player number.
- Existing requests are reused: LOG_READ, PAIRING, FORGET_ALL, REBOOT_DOWNLOAD.
- The pad's name is kept from its advertisement; the name shown can be the 4 hex digits of its
  address, e.g. `ea75`.

**Page (`web/index.html`, plain HTML + JS, no build step):**
- **Connect button:** `navigator.usb.requestDevice` filtered on 303A:81F0. After the first grant,
  `getDevices()` reconnects without asking again.
- **Four pad cards**, refreshed about 4 times a second: player, pad id, connected / asleep, battery bar,
  signal, last input. Buttons: rumble test and forget.
- **Bridge panel:** PC state, pairing on/off, forget all, live log.
- **Firmware update:** reboot the bridge into download mode (WebUSB), then flash with esptool-js
  (Apache-2.0) over Web Serial on the ROM port 303A:1001. The browser asks once to pick that port. The
  firmware `.bin` files are hosted next to the page.
- **Charging status** is not available: the pad's Battery Service has only a level. The page shows
  the level, and maybe a "rising" hint if that proves reliable.
- **Limits:** no notifications while the page is closed (e.g. low battery). The page can be installed
  as an app (PWA) in Edge to get a window and a taskbar icon, but it still only runs while open.

**Hosting:** GitHub Pages (Lars's choice, 2026-12-14). `.github/workflows/pages.yml` builds the firmware
on every push to main and publishes `web/` with that build in `web/firmware/`, so the page always
offers the firmware of the commit it was published from.

**Done when:** on this PC, in Edge, the page shows all four pads live with battery levels, rumble test
and forget work, and a firmware update from the page succeeds. Then the bridge is plugged into the
other PC, and the pads and the page work there without installing anything.

## Risks and open questions

- ~~Endpoint budget may cap players below four~~: four fit (M4).
- ~~XUSB20 without the receiver's headset interfaces may not bind~~: it binds (M4). The headset
  interfaces aren't needed.
- **Open (2026-12-15): Steam doubles pads.** On another PC, Steam showed pad 1 as two controllers, pad 2
  as two more and pads 3 and 4 not at all, while browsers showed four separate pads. Disproved: that
  Steam derives the pad from xusb22's `IG_xx` number and needs a real receiver's interface numbering
  (pads on 0, 2, 4, 6). Firmware 7d905f4 tried that layout, Steam still doubled, and the `IG_` numbers
  turned out not to follow the interface at all (`IG_00`-`03` on one PC, `IG_04`-`07` on another, `IG_04`
  and `IG_07` with two pads). Reverted.
  **First conclusion (2026-12-15), wrong:** "Unity reads XInput slots 0, 0, 1, 1", from a disassembly of
  UnityPlayer.dll's slot search; wired mode was made the default on the strength of it.
  **Resolved (2026-12-16): Steam Input plus a Unity bug, not the bridge.** A probe assembly loaded into
  Bopl Battle's Mono runtime (Frida, `mono_runtime_invoke`) listed Unity's own `InputSystem.devices`.
  With Steam Input on, Unity had eight `XInputControllerWindows`: Steam's four virtual pads (userIndex
  0-3, flags 4 = wired) and the four real wireless ones (userIndex 4-7, flags 6), each pad driving one of
  each. So every press joined two players, and two pads filled all four player slots, which is why the
  other two looked dead. Staggering the pads' arrival didn't change it. This is Unity bug ISXB-1615 and
  happens with a real Microsoft receiver too. Steam acts on it because xusb22 names every receiver pad
  045E:02A1; in wired mode the pads keep our 303A:81F0, which Steam doesn't treat as Xbox. With Steam
  Input disabled for the game (Properties → Controller), Unity had exactly four devices, userIndex 0-3,
  one per pad, and four `bridge.py press` presses joined four players. Receiver mode is the default
  again. Untried: whether an announce-packet field sets the `VEN_045E` xusb22 gives the children
  (`XUSB\TYPE_00\SUB_81\VEN_045E\REV_0003`; `30 03` and `50 81` in our announce match REV and SUB).
- **Receiver-mode details found by experiment, not from a spec:** Windows keeps a slot "not connected"
  until the pad sends the announce packet after `08 80`. Byte 25 of the announce is the XInput subtype
  (bit 7 = force feedback). Windows sends `00 00 00 40` and `00 00 02 80` after each connect; they're
  ignored without visible harm. The battery byte `00 00 00 13 <level>` reads as "unknown, full"; map
  the Stadia's real battery level onto it in M8.
- **Windows caches MS OS descriptor answers** per VID/PID/bcdDevice: bump bcdDevice whenever
  descriptors change, or clear `usbflags` in the registry.
- **Stadia BLE quirks** (RPA addresses, security level, connection parameters) unknown until M5.
- **Rev v0.1 silicon** has USB-OTG errata; M1 is there to catch problems early.
- **Logs in the four-player build:** answered — the XIAO has one USB port, so a zero-endpoint WinUSB
  debug interface (see endpoint budget). Needs a host-side USB library (pyusb + libusb) in `tools/`.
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
