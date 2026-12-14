# Stadia controller HID reports

Read on 2026-12-13 from a Stadia controller in Bluetooth mode, plugged in over USB
(`18D1:9400`, interface 1, "Stadia Controller rev. A") with `tools/hid_dump.py`.
The Linux `hid-google-stadiaff` driver binds the same VID/PID over USB and Bluetooth,
so the BLE Report Map is expected to be identical. Check it at the BLE milestone (M5).

Raw report descriptor (188 bytes):

```
05010905a10185030939150025073500463b0165147504950181427504950181030509091209110914091309
0d090c090b090f090e090809070905090409020901150025017501950f45006500810275019501810305010901a10009300931150126ff007508950
28102c00901a10009320935150126ff00750895028102c0050209c509c4150026ff00750895028102050c09e909ea09cd1500250175019503810275
05950181038505050f0997150027ffff0000751095029102c0
```

## Input report 3 (11 bytes including the ID)

| Byte | Bits | Content |
|---|---|---|
| 0 | | Report ID `0x03` |
| 1 | 0–3 | Hat switch, 0–7 = N, NE, E … NW, 8+ = centred (null state) |
| 1 | 4–7 | padding |
| 2–3 | 0–14 | 15 buttons, LSB first, in descriptor usage order: Button 18, 17, 20, 19, 13, 12, 11, 15, 14, 8, 7, 5, 4, 2, 1 |
| 3 | 7 | padding |
| 4 | | Left stick X, 1–255, centre 128 |
| 5 | | Left stick Y, 1–255, centre 128 |
| 6 | | Right stick X (usage Z), 1–255 |
| 7 | | Right stick Y (usage Rz), 1–255 |
| 8 | | Left trigger (usage Brake), 0–255 |
| 9 | | Right trigger (usage Accelerator), 0–255 |
| 10 | 0–2 | Consumer: Volume Up, Volume Down, Play/Pause (likely Assistant / Capture / Options; to confirm) |

The physical button behind each bit is not confirmed yet: press each one with
`tools/hid_dump.py --seconds 60` running. SDL's Stadia driver reads byte 2/3 masks; confirm against it
rather than guessing.

## Output report 5: rumble (5 bytes including the ID)

| Byte | Content |
|---|---|
| 0 | Report ID `0x05` |
| 1–2 | Strong (left, low-frequency) motor, uint16 little-endian, 0–65535 |
| 3–4 | Weak (right, high-frequency) motor, uint16 little-endian, 0–65535 |

Bluepad32 sends the same report over BLE (`STADIA_RUMBLE_REPORT_ID 0x05`, two `uint16_t`,
8-bit magnitude shifted left by 8).

## Behaviour seen

- Over USB the controller sends input reports only when something changes (2 s idle produced none).

## Over Bluetooth LE (seen by the bridge, M5)

- In pairing mode (Stadia + Y) the pad advertises connectable as `Stadia<4 chars>-<last 4 hex of address>`,
  e.g. `StadiaWJXS-ac37`, with appearance 0x03C4 (gamepad) and a public address. The HID service UUID
  (0x1812) is **not** in the advertisement or scan response, so the bridge matches on the name or the
  gamepad appearance, and it must merge the scan response (name) with the advertisement per address.
- "Just works" pairing with LE Secure Connections and bonding succeeds; key size 16.
- The pad sometimes asks for a 7.5 ms connection interval, latency 0, supervision timeout 4 s, right after
  connecting, but not reliably: on some boots no pad asked and the links stayed at NimBLE's default 41-50 ms,
  where the sticks lagged, stuttered and once stayed off-centre after release.
- The bridge therefore asks itself once a pad is set up. The ESP32-S3 controller (ESP-IDF 5.5.1) refuses
  LE Connection Update with HCI 0x12 unless the minimum and maximum interval are equal, and refuses anything
  under 13.75 ms with four links up. `CONFIG_BT_CTRL_CE_LENGTH_TYPE_CE` with 1.25 ms CE lengths didn't
  change that. A pad's own request for 7.5 ms was still accepted. Result: 13.75 ms per pad (avg ~7 ms wait).
- Asking for 7.5 ms in the connect parameters gave fast links, but pads connecting while others were busy
  then never finished encryption, so the bridge connects at the default and speeds up afterwards.
- HID service: input report 3 at a notify characteristic (props 0x12), output report 5 (rumble) at a
  write characteristic (props 0x0a, write with response). The Report Map (182 bytes) has the same layout
  as over USB.
- Notifications carry the 10 report bytes **without** the report ID: hat, buttons ×2, LX, LY, RX, RY,
  LT, RT, consumer byte. As over USB, reports are sent only on change.
- Button bits as SDL's driver (verified in Windows through the bridge): byte 1 (after the hat)
  0x10 Stadia, 0x20 Menu, 0x40 Options, 0x80 R3; byte 2 0x01 L3, 0x02 R1, 0x04 L1, 0x08 Y, 0x10 X,
  0x20 B, 0x40 A. Capture (0x01) and Assistant (0x02) have no Xbox 360 counterpart.
- Rumble: output report 5 written as `00 LL 00 RR` makes the pad rumble.
- When the link drops (bridge rebooted, or the bridge disconnects it), the pad advertises connectable for
  about **97 s** (measured once) and then goes quiet (sleeps). A bonded pad reconnects in about 1–2 s
  with the stored keys; the bond survives a bridge reboot (NVS).
- A bonded pad also asks for encryption itself, so the central sees two encryption-change events.
- Waking a sleeping bonded pad with its Stadia button: it advertises again (without its name in the
  advertisement), and the bridge reconnects it in about 1.7 s.
