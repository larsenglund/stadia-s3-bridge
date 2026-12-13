"""Dump a USB HID device's report descriptor and live input reports.

Used to learn the Stadia controller's report layout (VID 18D1, PID 9400) and,
later, to check what the bridge itself sends to the PC.

    uv run --python 3.11 --with hidapi tools/hid_dump.py            # Stadia
    uv run --python 3.11 --with hidapi tools/hid_dump.py --vid 303a --pid 1001 --seconds 5
"""

import argparse
import time

import hid

MAIN = {0x8: "Input", 0x9: "Output", 0xB: "Feature", 0xA: "Collection", 0xC: "End Collection"}
GLOBAL = {0x0: "Usage Page", 0x1: "Logical Min", 0x2: "Logical Max", 0x3: "Physical Min",
          0x4: "Physical Max", 0x5: "Unit Exponent", 0x6: "Unit", 0x7: "Report Size",
          0x8: "Report ID", 0x9: "Report Count", 0xA: "Push", 0xB: "Pop"}
LOCAL = {0x0: "Usage", 0x1: "Usage Min", 0x2: "Usage Max"}
SIGNED = {0x1, 0x2, 0x3, 0x4}


def describe(desc: bytes) -> list[str]:
    lines, i, depth = [], 0, 0
    while i < len(desc):
        b = desc[i]
        size = (0, 1, 2, 4)[b & 3]
        kind, tag = (b >> 2) & 3, b >> 4
        data = desc[i + 1:i + 1 + size]
        i += 1 + size
        u = int.from_bytes(data, "little") if data else 0
        s = int.from_bytes(data, "little", signed=True) if data else 0
        if kind == 0:
            if tag == 0xC:
                depth -= 1
            lines.append("  " * depth + f"{MAIN.get(tag, f'Main {tag:#x}')} {u:#04x}")
            if tag == 0xA:
                depth += 1
        elif kind == 1:
            value = s if tag in SIGNED else f"{u:#x}"
            lines.append("  " * depth + f"{GLOBAL.get(tag, f'Global {tag:#x}')} {value}")
        else:
            lines.append("  " * depth + f"{LOCAL.get(tag, f'Local {tag:#x}')} {u:#x}")
    return lines


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--vid", default="18d1")
    ap.add_argument("--pid", default="9400")
    ap.add_argument("--seconds", type=float, default=3.0, help="how long to print input reports")
    args = ap.parse_args()
    vid, pid = int(args.vid, 16), int(args.pid, 16)

    devices = hid.enumerate(vid, pid)
    if not devices:
        raise SystemExit(f"No HID device {vid:04x}:{pid:04x} found")
    for d in devices:
        print(f"{d['path'].decode(errors='replace')}  iface={d['interface_number']} "
              f"usage_page={d['usage_page']:#x} usage={d['usage']:#x} '{d['product_string']}'")

    dev = hid.device()
    dev.open_path(devices[0]["path"])
    desc = bytes(dev.get_report_descriptor())
    print(f"\nReport descriptor ({len(desc)} bytes): {desc.hex()}\n")
    print("\n".join(describe(desc)))

    print(f"\nInput reports for {args.seconds:.0f} s (only changes are printed):")
    dev.set_nonblocking(False)
    last, end = None, time.time() + args.seconds
    while time.time() < end:
        r = bytes(dev.read(64, 200))
        if r and r != last:
            print(f"{time.time():.3f}  {r.hex(' ')}")
            last = r
    dev.close()


if __name__ == "__main__":
    main()
