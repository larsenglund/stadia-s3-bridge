"""Talk to the bridge's USB debug interface (vendor control requests on EP0, Windows' WinUSB driver).

    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py log            # new log text
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py log --follow   # keep reading
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py pattern 0xF    # test pattern on players 1-4
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py pattern 0      # all players idle
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py press 0xF      # players 1-4 hold A (press 0: release)
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py connect 0x3    # receiver mode: players 1-2 present
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py pairing on|off  # accept new pads
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py forget-all     # delete pad bonds
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py reboot-download

The request codes match src/debug_if.h. Exit code 2 means the bridge wasn't found.
"""

import argparse
import struct
import sys
import time

import libusb_package
import usb.backend.libusb1
import usb.core

VID, PID = 0x303A, 0x81F0
ITF_DEBUG = 4   # set by open_bridge()

REQ_LOG_READ = 0x10
REQ_REBOOT_DOWNLOAD = 0x11
REQ_PATTERN = 0x12
REQ_CONNECT = 0x13
REQ_PAIRING = 0x14
REQ_FORGET_ALL = 0x15
REQ_STATUS = 0x16
REQ_RUMBLE_TEST = 0x17
REQ_FORGET_PAD = 0x18

HOST_NAMES = ["active", "asleep", "absent"]
PAD_STATES = ["free", "connecting", "securing", "setting up", "ready"]

VENDOR_ITF_IN = 0xC1   # device-to-host | vendor | interface
VENDOR_ITF_OUT = 0x41  # host-to-device | vendor | interface


def open_bridge():
    backend = usb.backend.libusb1.get_backend(find_library=libusb_package.find_library)
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is None:
        print(f"bridge {VID:04x}:{PID:04x} not found", file=sys.stderr)
        sys.exit(2)
    global ITF_DEBUG
    cfg = dev.get_active_configuration()
    # Interface 4, except 8 on firmware 7d905f4 (placeholders between the players, since reverted).
    itf = next((i.bInterfaceNumber for i in cfg if i.bInterfaceClass == 0xFF and i.bInterfaceSubClass == 0
                and i.bInterfaceProtocol == 0 and i.bNumEndpoints == 0), None)
    if itf is None:
        print("bridge found, but its firmware has no debug interface (older firmware)", file=sys.stderr)
        sys.exit(2)
    ITF_DEBUG = itf
    return dev


def read_log(dev):
    data = dev.ctrl_transfer(VENDOR_ITF_IN, REQ_LOG_READ, 0, ITF_DEBUG, 1024, timeout=1000)
    return bytes(data).decode("utf-8", errors="replace")


RESET_NAMES = ["unknown", "power-on", "software", "CRASH", "WATCHDOG", "brown-out", "USB", "other"]


def read_status(dev):
    """Parses bridge_status_t (src/debug_if.h)."""
    data = bytes(dev.ctrl_transfer(VENDOR_ITF_IN, REQ_STATUS, 0, ITF_DEBUG, 1024, timeout=1000))
    version, slot_size, slot_count, host, flags, reset = struct.unpack_from("<6B", data, 0)
    if version != 1:
        raise SystemExit(f"status version {version} not understood by this tool")
    uptime_ms, = struct.unpack_from("<I", data, 8)
    firmware = data[12:36].split(b"\0")[0].decode()
    slots = []
    for i in range(slot_count):
        o = 36 + i * slot_size
        state, sflags = data[o], data[o + 1]
        addr = ":".join(f"{b:02x}" for b in data[o + 2:o + 8])
        rssi, battery, itvl, age = struct.unpack_from("<bBHI", data, o + 8)
        name = data[o + 16:o + 36].split(b"\0")[0].decode(errors="replace")
        slots.append(dict(state=PAD_STATES[state] if state < len(PAD_STATES) else state, owned=bool(sflags & 1),
                          turned_off=bool(sflags & 2), addr=addr, rssi=rssi, battery=None if battery == 255 else battery,
                          interval_ms=itvl / 100, input_age_s=None if age == 0xFFFFFFFF else age / 1000, name=name))
    return dict(host=HOST_NAMES[host] if host < 3 else host, pairing=bool(flags & 1), remote_wakeup=bool(flags & 2),
                uptime_s=uptime_ms / 1000, firmware=firmware, slots=slots,
                reset=RESET_NAMES[reset] if reset < len(RESET_NAMES) else reset)


def command(dev, request, value=0):
    dev.ctrl_transfer(VENDOR_ITF_OUT, request, value, ITF_DEBUG, None, timeout=1000)


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    p_log = sub.add_parser("log")
    p_log.add_argument("--follow", action="store_true")
    p_log.add_argument("--seconds", type=float, default=0, help="with --follow: stop after this long")
    sub.add_parser("reboot-download")
    p_pat = sub.add_parser("pattern")
    p_pat.add_argument("mask", type=lambda s: int(s, 0))
    p_press = sub.add_parser("press")
    p_press.add_argument("mask", type=lambda s: int(s, 0))
    p_con = sub.add_parser("connect")
    p_con.add_argument("mask", type=lambda s: int(s, 0))
    p_pair = sub.add_parser("pairing")
    p_pair.add_argument("state", choices=["on", "off"])
    sub.add_parser("forget-all")
    sub.add_parser("status")
    p_rt = sub.add_parser("rumble-test")
    p_rt.add_argument("slot", type=int, help="0..3")
    p_fp = sub.add_parser("forget-pad")
    p_fp.add_argument("slot", type=int, help="0..3")
    args = ap.parse_args()

    dev = open_bridge()
    if args.cmd == "log":
        t_end = time.time() + args.seconds if args.seconds else None
        while True:
            while text := read_log(dev):
                sys.stdout.write(text)
                sys.stdout.flush()
            if not args.follow or (t_end and time.time() >= t_end):
                break
            time.sleep(0.1)
    elif args.cmd == "reboot-download":
        try:
            command(dev, REQ_REBOOT_DOWNLOAD)
        except usb.core.USBError as e:   # the device may drop off the bus before the status stage
            print(f"(request ended with: {e})")
        usb.util.dispose_resources(dev)
        backend = usb.backend.libusb1.get_backend(find_library=libusb_package.find_library)
        for _ in range(30):
            time.sleep(0.1)
            if usb.core.find(idVendor=VID, idProduct=PID, backend=backend) is None:
                print("rebooting into download mode")
                return 0
        print("the bridge is still there; the reboot request didn't work", file=sys.stderr)
        return 3
    elif args.cmd == "pattern":
        command(dev, REQ_PATTERN, args.mask)
    elif args.cmd == "press":
        command(dev, REQ_PATTERN, (args.mask & 0xF) << 4)   # pattern mask bits 4-7: hold A without the pattern
    elif args.cmd == "connect":
        command(dev, REQ_CONNECT, args.mask)
    elif args.cmd == "pairing":
        command(dev, REQ_PAIRING, 1 if args.state == "on" else 0)
    elif args.cmd == "forget-all":
        command(dev, REQ_FORGET_ALL)
    elif args.cmd == "status":
        st = read_status(dev)
        print(f"firmware {st['firmware']}, up {st['uptime_s']:.0f} s (started by {st['reset']}), PC {st['host']}, "
              f"pairing {'on' if st['pairing'] else 'off'}, remote wakeup {'allowed' if st['remote_wakeup'] else '-'}")
        for i, sl in enumerate(st["slots"]):
            age = "-" if sl["input_age_s"] is None else f"{sl['input_age_s']:.0f} s ago"
            bat = "?" if sl["battery"] is None else f"{sl['battery']}%"
            print(f"  player {i + 1}: {sl['state']:<10} {sl['addr']} {sl['name'] or '':<16} battery {bat:>4} "
                  f"rssi {sl['rssi']:>4} interval {sl['interval_ms']:.2f} ms  input {age}"
                  f"{'  owned' if sl['owned'] else ''}{'  turned off' if sl['turned_off'] else ''}")
    elif args.cmd == "rumble-test":
        command(dev, REQ_RUMBLE_TEST, args.slot)
    elif args.cmd == "forget-pad":
        command(dev, REQ_FORGET_PAD, args.slot)
    usb.util.dispose_resources(dev)
    return 0


if __name__ == "__main__":
    sys.exit(main())
