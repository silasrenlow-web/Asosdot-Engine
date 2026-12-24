#!/usr/bin/env python3
"""Fetches the macOS export template that asosdot_macos_templates_upload.sh sent from a Mac, and installs
it for the Asosdot editor on this Windows PC. Run it from your own terminal:

    python misc/scripts/asosdot_fetch_macos_templates.py

Needs the GitHub CLI, signed in to an account that can push to the repository (the upload is a draft).
The template it replaces is kept next to it as macos.previous.zip."""

import os
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
REPO = os.environ.get("ASOSDOT_REPO", "silasrenlow-web/Asosdot-Engine")
TAG = "mac-template-transfer"
BINARIES = "macos_template.app/Contents/MacOS/godot_macos_%s.universal"
CPUS = {0x01000007: "Intel", 0x0100000C: "Apple Silicon"}


def version():
    v = runpy.run_path(str(ROOT / "version.py"))
    parts = [str(v["asosdot_major"]), str(v["asosdot_minor"])]
    if v["asosdot_patch"]:
        parts.append(str(v["asosdot_patch"]))
    return ".".join(parts) + "." + v["asosdot_status"]


def gh(*args):
    program = shutil.which("gh")
    if program is None:
        sys.exit("The GitHub CLI (gh) is missing: install it and run 'gh auth login'.")
    result = subprocess.run([program, *args, "-R", REPO], capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit("GitHub: %s\nHas the Mac sent a template yet?" % result.stderr.strip())
    return result.stdout.strip()


def processors(template):
    """Which Macs the release binary in the template runs on, from its Mach-O header."""
    with template.open(BINARIES % "release") as binary:
        header = binary.read(8)
        if header[:4] == b"\xcf\xfa\xed\xfe" and len(header) == 8:
            # Built for one processor, without the universal wrapper.
            return CPUS.get(struct.unpack("<I", header[4:])[0], "unknown")
        if len(header) < 8 or struct.unpack(">I", header[:4])[0] != 0xCAFEBABE:
            return "unknown"
        count = struct.unpack(">I", header[4:])[0]
        names = [CPUS.get(struct.unpack(">5I", binary.read(20))[0], "unknown") for _ in range(min(count, 8))]
    return " and ".join(sorted(names))


def install(source, folder):
    folder.mkdir(parents=True, exist_ok=True)
    target = folder / "macos.zip"
    if target.exists():
        os.replace(target, folder / "macos.previous.zip")
    shutil.copy2(source, target)
    print("Installed", target)


def main():
    if len(sys.argv) > 1:
        print(__doc__)
        return
    appdata = os.environ.get("APPDATA")
    if not appdata:
        sys.exit("This script is for Windows.")

    with tempfile.TemporaryDirectory() as temp:
        print("Downloading from %s..." % REPO)
        gh("release", "download", TAG, "--pattern", "macos.zip", "--dir", temp, "--clobber")
        downloaded = Path(temp) / "macos.zip"
        try:
            with zipfile.ZipFile(downloaded) as template:
                names = template.namelist()
                if BINARIES % "release" not in names:
                    sys.exit("What came down is not a macOS export template. Nothing was changed.")
                runs_on = processors(template)
                has_debug = BINARIES % "debug" in names
        except zipfile.BadZipFile:
            sys.exit("The download is damaged. Nothing was changed; run this again.")
        print(gh("release", "view", TAG, "--json", "body", "--jq", ".body"))
        print("Processors: %s.%s" % (runs_on, "" if has_debug else " No debug build: Export With Debug will fail."))

        install(downloaded, Path(appdata) / "Asosdot" / "export_templates" / ("asosdot." + version()))
        # Also where make_export_templates.py packs it from.
        install(downloaded, ROOT / "bin")

    print("Done. When exporting a Mac game on Windows, save it as a .zip.")


if __name__ == "__main__":
    main()
