"""PlatformIO extra script: button-free upload.

Before `pio run -t upload`, find the ESP32-S3 ROM download port (USB-Serial/JTAG, 303A:1001). If the
board is running our firmware instead, ask it to reboot into download mode through the debug interface
(tools/bridge.py), or, for older firmware with a CDC log port, with a 1200-baud touch. Then point the
upload at the ROM port. No --upload-port needed.
"""

import os
import subprocess
import time

from serial.tools import list_ports

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

ESPRESSIF_VID = 0x303A
ROM_PID = 0x1001


def rom_port():
    for p in list_ports.comports():
        if p.vid == ESPRESSIF_VID and p.pid == ROM_PID:
            return p.device
    return None


def before_upload(source, target, env):
    port = rom_port()
    if not port:
        root = env.subst("$PROJECT_DIR")
        cmd = ["uv", "run", "--quiet", "--python", "3.11", "--with", "pyusb", "--with", "libusb-package",
               os.path.join(root, "tools", "bridge.py"), "reboot-download"]
        print("Asking the bridge to reboot into download mode ...")
        if subprocess.run(cmd, cwd=root).returncode != 0:
            for p in list_ports.comports():
                if p.vid == ESPRESSIF_VID and p.pid != ROM_PID:
                    print(f"Bridge not found; 1200-baud touch on {p.device} (older firmware with a CDC port)")
                    env.TouchSerialPort(p.device, 1200)
        for _ in range(100):
            time.sleep(0.1)
            port = rom_port()
            if port:
                break
    if not port:
        env.Exit("No ESP32-S3 download port. Hold BOOT, tap RESET, release BOOT, and upload again.")
    print(f"Upload port: {port} (ROM download mode)")
    env.Replace(UPLOAD_PORT=port)


env.AddPreAction("upload", before_upload)  # noqa: F821
