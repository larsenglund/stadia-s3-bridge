# Stadia S3 Bridge

[![Featured on Hackaday](https://img.shields.io/badge/Featured%20on-Hackaday-1a1a1a?logo=hackaday&logoColor=white)](https://hackaday.com/2026/12/17/a-bluetooth-bridge-for-google-stadia-controllers/)

The project was featured on Hackaday on 17 December 2026:
[A Bluetooth Bridge For Google Stadia Controllers](https://hackaday.com/2026/12/17/a-bluetooth-bridge-for-google-stadia-controllers/).

An ESP32-S3 dongle that connects up to four Google Stadia controllers to a Windows PC over Bluetooth and
shows them to Windows as Xbox 360 controllers.

<p align="center">
  <img src="docs/images/stadia-controller.jpg" alt="A white Google Stadia controller" height="230">
  &nbsp;&nbsp;&nbsp;
  <img src="https://files.seeedstudio.com/wiki/SeeedStudio-XIAO-ESP32S3/img/xiaoesp32s3.jpg" alt="Seeed Studio XIAO ESP32S3 board" height="230">
</p>

## Why

I wanted to use four Stadia controllers for local multiplayer games in Steam, without cables. Once they are
switched to Bluetooth mode they can pair with a PC, but Windows' own Bluetooth support for them isn't great.
They show up as generic gamepads rather than Xbox controllers, so a lot of games don't see them unless Steam
Input translates. Rumble doesn't work, because the controller doesn't declare it over Bluetooth and Windows
drops it. There are also plenty of reports of controllers dropping out once three or four share one PC
Bluetooth adapter. On top of that, the PC I started with had no Bluetooth at all, and running the controllers
on USB cables was flaky.

So this project moves the Bluetooth part out of Windows. A Seeed Studio XIAO ESP32S3 plugged into the PC
pairs with the controllers, keeps the pairings, and reconnects a controller when you press its Stadia button.
To Windows it looks like an Xbox 360 wireless receiver with up to four controllers, using Windows' own driver.
Games and Steam see ordinary Xbox controllers, with rumble and battery level, and nothing needs installing.

The [control page](https://larsenglund.github.io/stadia-s3-bridge/) runs in Edge or Chrome. It installs and
updates the firmware, shows each controller's status, and pairs or forgets controllers:

<p align="center">
  <a href="https://larsenglund.github.io/stadia-s3-bridge/"><img src="docs/images/control-page.png" alt="The control page: four paired controllers, bridge status, and the Bluetooth mode and Steam Input guides" width="760"></a>
</p>

## Features

- **Four controllers at once.** Each one keeps its player number, saved in the dongle.
- **Reconnects by itself.** Press a controller's Stadia button and it's back in about 2 seconds.
- **Works like an Xbox wireless receiver.** Windows and Steam show each controller's battery. Rumble works,
  and Windows can turn a controller off.
- **Wakes the PC.** Press a Stadia button while the PC sleeps. When the PC is off, the dongle lets the
  controllers go.
- **Firmware updates from the browser.** The control page flashes the board over USB, with no buttons and no
  tools. Each push to `main` publishes a new build.

## What you need

| | |
|---|---|
| **[Seeed Studio XIAO ESP32S3](https://www.seeedstudio.com/XIAO-ESP32S3-p-5627.html)** | US$7.49 at Seeed (December 2026). Attach the U.FL antenna that comes with it, because Bluetooth goes through it. Tested with the plain XIAO ESP32S3 only; the Sense and Plus versions have the same chip but haven't been tried. |
| **A USB-C data cable** | Charge-only cables don't work: Windows won't see the board, and the page reports no compatible devices. |
| **1–4 Google Stadia controllers in Bluetooth mode** | See step 2. Charge them on any USB charger. |
| **Windows 10 or 11, plus Edge or Chrome** | Both tested. Edge or Chrome is only needed for the control page. |

## Setup

### 1. Install the firmware

1. Hold the **BOOT** button on the XIAO (marked **B**) while plugging it into the PC.
2. Open the [control page](https://larsenglund.github.io/stadia-s3-bridge/) and click **install the firmware**
   in the help list. Pick the port named **USB JTAG/serial debug unit** and wait until it finishes.
3. The board restarts as the bridge. Click **Connect to the bridge** and pick **Stadia S3 Bridge**.

Updates after that are one click, **Update firmware…**, with no buttons.

### 2. Put each controller in Bluetooth mode (once)

Stadia controllers came in Wi-Fi mode, which only talked to Google's servers. Google released a permanent
**Bluetooth mode** update when Stadia shut down. Google's own page (stadia.google.com/controller) is now
gone, but a community backup of the same tool still works:
**[Stadia Controller Flashing utility](https://luigimannoni.github.io/stadia-controller-flasher/)**. It's
unofficial, so use it at your own risk.

1. Open the tool in Chrome or Edge and connect the controller with a USB-C data cable.
2. Follow its steps: hold the buttons it shows while plugging the controller in, then let the browser verify,
   download and install the update. Leave the cable in until it says it's done.
3. Unplug the controller and hold the Stadia button for 4 seconds to turn it on.

A controller that already pairs with a phone over Bluetooth is in Bluetooth mode already.

### 3. Pair the controllers with the bridge

On the control page, keep **Accept new pads** on. On each controller, hold **Y + Stadia** for 2 seconds until
the light flashes orange. It pairs within a few seconds and the light stays steady. Controllers get players 1–4
in the order you pair them.

### 4. Steam: turn off Steam Input for Unity games

Some games, mostly ones made in Unity such as Bopl Battle, see every controller twice when Steam launches
them: once directly, and once as Steam Input's virtual copy. One button press then joins two players, and
two controllers fill all four slots. This is a known Unity bug,
[ISXB-1615](https://issuetracker.unity3d.com/issues/multiple-devices-are-detected-when-using-a-singular-xbox-360-wireless-controller-with-steam-input-enabled),
and Microsoft's own Xbox 360 wireless receiver triggers it too.

- **For one game:** in the Steam Library, right-click the game → **Properties** → **Controller**, and set the
  override to **Disable Steam Input**.
- **For every game:** Steam → **Settings** → **Controller**, and turn off **Enable Steam Input for Xbox
  controllers**.

The controllers are Xbox 360 controllers to Windows, so games don't need Steam's remapping.

## Everyday use

- **Wake a controller:** press its Stadia button. Controllers turn themselves off after a while without input.
- **Which one is which?** Click **Rumble** on the control page to buzz a controller.
- **The Stadia button** acts as the Xbox Guide button, so it opens Xbox Game Bar or the Steam overlay. To stop
  that, go to Windows Settings → Gaming → Xbox Game Bar.
- **Forget all controllers:** hold the bridge's BOOT button for 5 seconds, or click **Forget all pads** on the
  page. Then pair them again.
- **LED:** on while at least one controller is connected.
- Windows numbers controllers in the order they connect, as with a real Xbox receiver. The bridge's fixed
  player numbers only decide the order when several controllers come on together.

## Enclosure

[`hardware/enclosure/`](hardware/enclosure/) has a two-part snap-together case for the board and its antenna. It
prints without supports, and the BOOT button, LED and USB-C stay reachable. Its README covers print settings and
how the antenna goes in.

![Printable case, exploded and assembled](hardware/enclosure/render.png)

## Troubleshooting

- **"No compatible devices found" when installing:** try another cable, since many USB-C cables only charge.
  Hold BOOT while plugging the board in.
- **A gamepad test site shows no controllers:** browsers hide controllers from a page until a button is pressed
  while that tab is in front. If it still shows none, restart the browser fully (`edge://restart` or
  `chrome://restart`). A browser that had been running since before the bridge was first plugged in didn't
  see the controllers, while a freshly started one did.
- **One press joins two players in a game:** turn off Steam Input for that game (setup step 4).
- **The bridge restarted by itself:** the control page shows why, next to "Up". A crash, watchdog reset or
  power dip shows in red.
- **The bridge doesn't show up after an interrupted update:** hold BOOT while plugging it in and install the
  firmware again from the page.

---

## How it works

```
 Stadia controller ×4 ──Bluetooth LE (HID over GATT)──▶ XIAO ESP32S3 ──USB──▶ Windows (xusb22) ──▶ Steam / games
                                                        ├ NimBLE host: bonding, reconnect, rumble out
                                                        ├ 4 player slots, fixed pad ↔ player mapping
                                                        └ TinyUSB: one Xbox 360 interface per player
                                                          + a WinUSB debug interface for the page
```

The bridge is USB 303A:81F0. An MS OS 2.0 descriptor makes Windows bind its own Xbox 360 driver (xusb22) to
each player interface, so no driver install is needed. By default (`src/bridge_config.h`) the bridge behaves
like an Xbox 360 wireless receiver: a player shows up only while its controller is connected, Windows and
Steam see its battery, and Windows can turn a controller off.

Wired mode (`BRIDGE_RECEIVER_MODE 0`) instead shows four wired Xbox 360 controllers that always exist, without
battery. Steam doesn't treat wired mode's 303A:81F0 as an Xbox controller, so it avoids the Unity double-device
bug without changing Steam settings.

Windows caches the MS OS descriptor answer per VID/PID/bcdDevice, so `src/usb_desc.c` bumps
`BRIDGE_BCD_DEVICE` whenever the interface layout changes.

The control page (`web/index.html`) talks to the bridge's debug interface over WebUSB, and flashes it over
Web Serial with [esptool-js](https://github.com/espressif/esptool-js). GitHub Actions builds the firmware and
publishes it with the page to GitHub Pages on every push to `main`.

More detail:
- [PLAN.md](PLAN.md): the design, its decisions, the milestones, and what went wrong on the way.
- [docs/stadia-hid.md](docs/stadia-hid.md): the controller's report format.

## Building from source (PowerShell)

ESP-IDF 5.5.1 through PlatformIO (pioarduino 55.03.35). ESP-IDF refuses Git Bash. On the author's PC the
`pio` on PATH runs on the wrong Python, so the commands below use the penv copy:

```powershell
$pio = "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe"
& $pio run                    # build
& $pio run --target upload    # flash: no port, no buttons
```

Flashing needs no buttons and no COM port. `tools/pio_upload.py` asks the running firmware, over its USB debug
interface, to hand the USB PHY back to the USB-Serial/JTAG block and reboot into ROM download mode
(`src/download_mode.c`). It then finds the ROM port by VID/PID and uploads there, and the board resets back into
the app. If the firmware is ever too broken to answer, hold **BOOT**, tap **RESET**, release BOOT, and run the
upload again.

After changing `sdkconfig.defaults`, delete the generated `sdkconfig.esp32s3` so it is rebuilt from it.

To test the page locally: run `pio run`, then `python tools/web_firmware.py`, then
`python -m http.server 8765 --directory web`, and open http://localhost:8765 in Edge.
`tools/webtest/` runs the page's status parser and firmware update against a real bridge from Node.

### Host-side tools

`$b` saves typing:

```powershell
$b = @('run','--quiet','--python','3.11','--with','pyusb','--with','libusb-package','tools/bridge.py')
uv @b status                 # firmware, uptime, and each player: state, battery, signal
uv @b log --follow           # firmware log (ESP_LOG ring buffer over the debug interface)
uv @b connect 0xF            # receiver mode: show players 1-4 as connected (bitmask)
uv @b pattern 0xF            # test pattern on players 1-4; 0 = idle
uv @b press 0xF              # players 1-4 hold A (no pad needed; `press 0` releases), e.g. to join a game
uv @b pairing on|off         # accept new Stadia pads (on at boot) / only reconnect bonded ones
uv @b forget-all             # delete all pad bonds
uv @b reboot-download        # what the upload hook does
python tools/xinput_test.py                     # XInput slots 0-3 as games see them: type, battery, input
python tools/xinput_test.py --rumble 0 200 50   # rumble slot 0 for 1 s (left, right 0..255)
python tools/xinput_test.py --power-off 0       # Windows' "turn off controller" on slot 0
uv run --python 3.11 --with hidapi tools/hid_dump.py   # a Stadia pad over USB (18D1:9400)
```

## Status

Working with four controllers on Windows 10 and 11: pairing, reconnecting, rumble, battery, PC sleep and wake, and
firmware updates from the browser. Tested in Steam with Bopl Battle. See [PLAN.md](PLAN.md) for the milestones
and what's left.

## Licence and credits

MIT (see [LICENSE](LICENSE)).

- `web/vendor/esptool-js/` is esptool-js by Espressif (Apache-2.0), which bundles pako (MIT). Their licences
  are in that folder.
- Button bits follow SDL's Stadia driver (zlib licence). The Xbox 360 wireless-receiver messages follow
  published captures and the Linux xpad driver. No code from them is included.
- Stadia controller photo: [Ubahnverleih, Wikimedia Commons](https://commons.wikimedia.org/wiki/File:Google_Stadia_Controller.jpg),
  CC0.
- XIAO ESP32S3 photo: © Seeed Studio, shown from
  [Seeed's wiki](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/) and not stored in this repo.
- Not affiliated with Google or Seeed Studio. Stadia is a trademark of Google LLC.
