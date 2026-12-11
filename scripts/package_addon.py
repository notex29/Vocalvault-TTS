#!/usr/bin/env python3
"""Package addon/ into dist/vocalVault-<version>.nvda-addon."""

import os
import re
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ADDON_DIR = os.path.join(ROOT, "addon")
DIST_DIR = os.path.join(ROOT, "dist")


def get_version():
    manifest_path = os.path.join(ADDON_DIR, "manifest.ini")
    with open(manifest_path, "r", encoding="utf-8") as f:
        text = f.read()
    m = re.search(r"^version\s*=\s*([^\s]+)", text, re.MULTILINE)
    return m.group(1) if m else "0.0"


def main():
    os.makedirs(DIST_DIR, exist_ok=True)
    version = get_version()
    out_path = os.path.join(DIST_DIR, f"vocalVault-{version}.nvda-addon")

    with zipfile.ZipFile(out_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for root, dirs, files in os.walk(ADDON_DIR):
            dirs[:] = [d for d in sorted(dirs) if d != "__pycache__"]
            for fn in sorted(files):
                if fn.endswith((".pyc", ".pyo")):
                    continue
                full = os.path.join(root, fn)
                rel = os.path.relpath(full, ADDON_DIR)
                zf.write(full, rel)

    print(f"Created {out_path} ({os.path.getsize(out_path):,} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
