#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Bundle the DM-32UV codeplug editor for offline use, from Capsule's own site (w5adh/w5adh-flasher), bound to the
firmware being published: the editor as the site serves it, its release inventory and footer stamps set from the
firmware manifests in --firmware-dir.

    python3 tools/package_cps.py [--source REPO_OR_DIR] [--ref BRANCH_OR_COMMIT] [--out ZIP] [--firmware-dir DIR]
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[1]
# The site the editor comes from: Capsule's web flasher and codeplug editor
URL = "https://github.com/w5adh/w5adh-flasher.git"
REF = "main"
INSTRUCTIONS = """DM-32UV Codeplug Editor / Editor de codeplug DM-32UV (Capsule)

Extract this folder, then run / Descomprime esta carpeta y ejecuta:
  python3 -m http.server 8000 --bind 127.0.0.1
Windows:
  py -m http.server 8000 --bind 127.0.0.1
English: http://localhost:8000/en/codeplug/
Español: http://localhost:8000/codeplug/
Open in Chrome or Edge. Use the programming cable with the radio booted normally.
"""


def package(out, source=URL, ref=REF, firmware_dir=ROOT / "dist"):
    manifests = sorted(Path(firmware_dir).resolve().glob("rfoundry-dm32-*.json"))
    if not manifests:
        raise ValueError(f"No firmware manifests in {firmware_dir}")
    with tempfile.TemporaryDirectory() as tmp:
        tree = Path(tmp)
        def git(*args):
            subprocess.run(["git", "-C", tree, *args], check=True)
        git("init", "-q")
        git("fetch", "-q", "--depth=1", str(source), ref)
        git("checkout", "-q", "--detach", "FETCH_HEAD")
        # Bind the offline release inventory and the footer stamps to the firmware being published
        subprocess.run([sys.executable, tree / "tools/set_firmware.py", *manifests], check=True)
        # Offline: no install prompt or service worker
        for name in ("codeplug/index.html", "en/codeplug/index.html"):
            p = tree / name
            html = re.sub(r'<script[^>]*src="[^"]*/(?:pwa|kofi-supporters|visit-counter)\.js[^"]*"[^>]*></script>', "",
                          p.read_text(encoding="utf-8"))
            p.write_text(html, encoding="utf-8")
        paths = ["LICENSE", "NOTICE", "codeplug/index.html", "en/codeplug/index.html", "manifest.webmanifest"]
        for directory in ("static", "data"):
            paths.extend(p.relative_to(tree).as_posix() for p in sorted((tree / directory).rglob("*")) if p.is_file())
        out.parent.mkdir(parents=True, exist_ok=True)
        with ZipFile(out, "w", ZIP_DEFLATED) as z:
            for name in paths:
                z.write(tree / name, name)
            z.writestr("README.txt", INSTRUCTIONS)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--source", default=URL, help="the site's Git repository or a local clone")
    parser.add_argument("--ref", default=REF, help="branch or commit of the site to package")
    parser.add_argument("--out", type=Path, default=ROOT / "dist/dm32-codeplug-editor.zip")
    parser.add_argument("--firmware-dir", type=Path, default=ROOT / "dist", help="packaged firmware manifests and images")
    args = parser.parse_args()
    package(args.out, args.source, args.ref, args.firmware_dir)
