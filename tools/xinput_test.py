"""Read XInput controllers through Windows' own xinput1_4.dll, the API games and Steam use.

    python tools/xinput_test.py                    # print state changes of all 4 slots for 5 s
    python tools/xinput_test.py --seconds 20
    python tools/xinput_test.py --rumble 0 200 50  # set slot 0 rumble (left, right 0..255) for 1 s, then off
    python tools/xinput_test.py --power-off 0      # "turn off controller" on slot 0 (what Steam's menu does)

No packages needed (ctypes). Windows only.
"""

import argparse
import ctypes
import sys
import time
from ctypes import wintypes

BUTTONS = [
    (0x0001, "Up"), (0x0002, "Down"), (0x0004, "Left"), (0x0008, "Right"),
    (0x0010, "Start"), (0x0020, "Back"), (0x0040, "LS"), (0x0080, "RS"),
    (0x0100, "LB"), (0x0200, "RB"), (0x0400, "Guide"),
    (0x1000, "A"), (0x2000, "B"), (0x4000, "X"), (0x8000, "Y"),
]


class XINPUT_GAMEPAD(ctypes.Structure):
    _fields_ = [
        ("wButtons", wintypes.WORD),
        ("bLeftTrigger", ctypes.c_ubyte),
        ("bRightTrigger", ctypes.c_ubyte),
        ("sThumbLX", ctypes.c_short),
        ("sThumbLY", ctypes.c_short),
        ("sThumbRX", ctypes.c_short),
        ("sThumbRY", ctypes.c_short),
    ]


class XINPUT_STATE(ctypes.Structure):
    _fields_ = [("dwPacketNumber", wintypes.DWORD), ("Gamepad", XINPUT_GAMEPAD)]


class XINPUT_VIBRATION(ctypes.Structure):
    _fields_ = [("wLeftMotorSpeed", wintypes.WORD), ("wRightMotorSpeed", wintypes.WORD)]


class XINPUT_CAPABILITIES(ctypes.Structure):
    _fields_ = [
        ("Type", ctypes.c_ubyte),
        ("SubType", ctypes.c_ubyte),
        ("Flags", wintypes.WORD),
        ("Gamepad", XINPUT_GAMEPAD),
        ("Vibration", XINPUT_VIBRATION),
    ]


class XINPUT_BATTERY_INFORMATION(ctypes.Structure):
    _fields_ = [("BatteryType", ctypes.c_ubyte), ("BatteryLevel", ctypes.c_ubyte)]


BATTERY_TYPES = {0: "disconnected", 1: "wired", 2: "alkaline", 3: "NiMH", 0xFF: "unknown"}
BATTERY_LEVELS = {0: "empty", 1: "low", 2: "medium", 3: "full"}
SUBTYPES = {0: "unknown", 1: "gamepad", 2: "wheel", 3: "arcade stick", 4: "flight stick", 5: "dance pad",
            6: "guitar", 8: "drum kit"}

ERROR_SUCCESS = 0
ERROR_DEVICE_NOT_CONNECTED = 1167

xinput = ctypes.WinDLL("xinput1_4.dll")


def power_off_function():
    """Undocumented XInputPowerOffController(DWORD user_index), export ordinal 103 (xinput1_3; some
    builds of xinput1_4 have it too)."""
    for dll in ("xinput1_4.dll", "xinput1_3.dll"):
        try:
            lib = ctypes.WinDLL(dll)
            return ctypes.WINFUNCTYPE(wintypes.DWORD, wintypes.DWORD)((103, lib)), dll
        except (OSError, AttributeError):
            continue
    return None, None


def get_state(slot):
    st = XINPUT_STATE()
    rc = xinput.XInputGetState(slot, ctypes.byref(st))
    return st if rc == ERROR_SUCCESS else None


def describe(g):
    pressed = "+".join(name for bit, name in BUTTONS if g.wButtons & bit) or "-"
    return (f"btn {pressed:<16} LT {g.bLeftTrigger:3} RT {g.bRightTrigger:3} "
            f"L ({g.sThumbLX:6},{g.sThumbLY:6}) R ({g.sThumbRX:6},{g.sThumbRY:6})")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seconds", type=float, default=5.0)
    ap.add_argument("--rumble", nargs=3, type=int, metavar=("SLOT", "LEFT", "RIGHT"))
    ap.add_argument("--power-off", type=int, metavar="SLOT")
    args = ap.parse_args()

    for slot in range(4):
        caps = XINPUT_CAPABILITIES()
        rc = xinput.XInputGetCapabilities(slot, 0, ctypes.byref(caps))
        if rc == ERROR_SUCCESS:
            bat = XINPUT_BATTERY_INFORMATION()
            xinput.XInputGetBatteryInformation(slot, 0, ctypes.byref(bat))
            print(f"slot {slot}: connected, {SUBTYPES.get(caps.SubType, caps.SubType)} (subtype {caps.SubType}), "
                  f"flags 0x{caps.Flags:04x}, battery {BATTERY_TYPES.get(bat.BatteryType, bat.BatteryType)} "
                  f"{BATTERY_LEVELS.get(bat.BatteryLevel, bat.BatteryLevel)}")
        else:
            print(f"slot {slot}: {'not connected' if rc == ERROR_DEVICE_NOT_CONNECTED else f'error {rc}'}")

    if args.power_off is not None:
        fn, dll = power_off_function()
        if fn is None:
            print("power off: no XInputPowerOffController (ordinal 103) in xinput1_4.dll or xinput1_3.dll")
            return 1
        rc = fn(args.power_off)
        print(f"power off slot {args.power_off} via {dll}: rc {rc}")
        return 0

    if args.rumble:
        slot, left, right = args.rumble
        vib = XINPUT_VIBRATION(left * 257, right * 257)
        rc = xinput.XInputSetState(slot, ctypes.byref(vib))
        print(f"rumble slot {slot} left {left} right {right}: rc {rc}")
        time.sleep(1.0)
        xinput.XInputSetState(slot, ctypes.byref(XINPUT_VIBRATION(0, 0)))
        print("rumble off")
        return 0

    last = {}
    packets = {}
    t_end = time.time() + args.seconds
    t0 = time.time()
    while time.time() < t_end:
        for slot in range(4):
            st = get_state(slot)
            if st is None:
                continue
            first = packets.setdefault(slot, st.dwPacketNumber)
            line = describe(st.Gamepad)
            if last.get(slot) != line:
                last[slot] = line
                print(f"{time.time() - t0:6.2f}s slot {slot} pkt {st.dwPacketNumber - first:6}  {line}")
        time.sleep(0.05)
    return 0


if __name__ == "__main__":
    sys.exit(main())
