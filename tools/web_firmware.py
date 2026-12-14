"""Copies the built firmware into web/firmware/ with a manifest, for the web page's "Update firmware".

Run after `pio run`. GitHub Actions does the same before publishing web/ to GitHub Pages; locally it
lets the page be tested from `python -m http.server --directory web`. web/firmware/ is not in git.

    python tools/web_firmware.py
"""

import datetime
import hashlib
import json
import pathlib
import re
import shutil
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / ".pio" / "build" / "esp32s3"
OUT = ROOT / "web" / "firmware"
# ESP32-S3 flash layout as PlatformIO flashes it (see `pio run -t upload -v`).
FILES = [("bootloader.bin", 0x0), ("partitions.bin", 0x8000), ("firmware.bin", 0x10000)]


def main():
    missing = [name for name, _ in FILES if not (BUILD / name).exists()]
    if missing:
        sys.exit(f"missing in {BUILD}: {', '.join(missing)} (run `pio run` first)")
    header = (ROOT / "src" / "bridge_version.h").read_text(encoding="utf-8")
    version = re.search(r'#define BRIDGE_VERSION "([^"]*)"', header).group(1)
    if OUT.exists():
        shutil.rmtree(OUT)
    OUT.mkdir(parents=True)
    files = []
    for name, offset in FILES:
        data = (BUILD / name).read_bytes()
        (OUT / name).write_bytes(data)
        files.append({"path": name, "offset": offset, "size": len(data), "md5": hashlib.md5(data).hexdigest()})
    manifest = {
        "version": version,
        "built": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d %H:%M UTC"),
        "chip": "ESP32-S3",
        "files": files,
    }
    (OUT / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"web/firmware: {version}, " + ", ".join(f"{f['path']} @0x{f['offset']:x}" for f in files))


if __name__ == "__main__":
    main()
