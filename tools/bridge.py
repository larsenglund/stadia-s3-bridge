"""Talk to the bridge's USB debug interface (vendor control requests on EP0, Windows' WinUSB driver).

    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py log            # new log text
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py log --follow   # keep reading
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py pattern 0xF    # test pattern on players 1-4
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py pattern 0      # all players idle
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py connect 0x3    # receiver mode: players 1-2 present
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py pairing on|off  # accept new pads
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py forget-all     # delete pad bonds
    uv run --python 3.11 --with pyusb --with libusb-package tools/bridge.py reboot-download

The request codes match src/debug_if.h. Exit code 2 means the bridge wasn't found.
"""

import argparse
import sys
import time

import libusb_package
import usb.backend.libusb1
import usb.core

VID, PID = 0x303A, 0x81F0
ITF_DEBUG = 4

REQ_LOG_READ = 0x10
REQ_REBOOT_DOWNLOAD = 0x11
REQ_PATTERN = 0x12
REQ_CONNECT = 0x13
REQ_PAIRING = 0x14
REQ_FORGET_ALL = 0x15

VENDOR_ITF_IN = 0xC1   # device-to-host | vendor | interface
VENDOR_ITF_OUT = 0x41  # host-to-device | vendor | interface


def open_bridge():
    backend = usb.backend.libusb1.get_backend(find_library=libusb_package.find_library)
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is None:
        print(f"bridge {VID:04x}:{PID:04x} not found", file=sys.stderr)
        sys.exit(2)
    cfg = dev.get_active_configuration()
    if not any(i.bInterfaceNumber == ITF_DEBUG and i.bInterfaceClass == 0xFF and i.bInterfaceSubClass == 0
               and i.bNumEndpoints == 0 for i in cfg):
        print(f"bridge found, but its firmware has no debug interface {ITF_DEBUG} (older firmware)", file=sys.stderr)
        sys.exit(2)
    return dev


def read_log(dev):
    data = dev.ctrl_transfer(VENDOR_ITF_IN, REQ_LOG_READ, 0, ITF_DEBUG, 1024, timeout=1000)
    return bytes(data).decode("utf-8", errors="replace")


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
    p_con = sub.add_parser("connect")
    p_con.add_argument("mask", type=lambda s: int(s, 0))
    p_pair = sub.add_parser("pairing")
    p_pair.add_argument("state", choices=["on", "off"])
    sub.add_parser("forget-all")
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
    elif args.cmd == "connect":
        command(dev, REQ_CONNECT, args.mask)
    elif args.cmd == "pairing":
        command(dev, REQ_PAIRING, 1 if args.state == "on" else 0)
    elif args.cmd == "forget-all":
        command(dev, REQ_FORGET_ALL)
    usb.util.dispose_resources(dev)
    return 0


if __name__ == "__main__":
    sys.exit(main())
