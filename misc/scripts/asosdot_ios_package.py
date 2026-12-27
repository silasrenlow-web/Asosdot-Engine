#!/usr/bin/env python3
"""Packs ios.zip, the iOS export template, from the libraries that scons has built. asosdot_ios_templates.sh calls it.

    python3 misc/scripts/asosdot_ios_package.py --bin bin --out bin/ios.zip

It takes bin/libgodot.ios.template_release.arm64.a and the debug one, whichever are there, and the camera libraries that
belong to them. scons can do it too (generate_bundle=yes), but that expects two things Asosdot does not build:

- MoltenVK. Asosdot draws with Metal, so the exported Xcode project must not ask for it.
- The libraries for the simulator, which has no Metal renderer. The template must not promise them.
"""

import argparse
import plistlib
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
TEMPLATE = ROOT / "misc" / "dist" / "apple_embedded_xcode"
PROJECT = "godot_apple_embedded.xcodeproj/project.pbxproj"
DEVICE = "ios-arm64"
CONFIGURATIONS = ("release", "debug")


def project_without_moltenvk(text: str) -> str:
    lines = text.splitlines(keepends=True)
    kept = [line for line in lines if "$moltenvk_" not in line]
    if len(lines) - len(kept) != 4:
        sys.exit("The Xcode project in misc/dist/apple_embedded_xcode has changed: look for $moltenvk_ in it.")
    return "".join(kept)


def device_only(info: bytes) -> bytes:
    plist = plistlib.loads(info)
    plist["AvailableLibraries"] = [lib for lib in plist["AvailableLibraries"] if lib["LibraryIdentifier"] == DEVICE]
    if len(plist["AvailableLibraries"]) != 1:
        sys.exit("The Info.plist of an xcframework in misc/dist/apple_embedded_xcode has changed.")
    return plistlib.dumps(plist)


def pack(bin_dir: Path, out: Path) -> list:
    packed = []
    out.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
        for path in sorted(TEMPLATE.rglob("*")):
            name = path.relative_to(TEMPLATE).as_posix()
            if path.is_dir() or ".xcframework/" in name:
                continue
            if name == PROJECT:
                archive.writestr(name, project_without_moltenvk(path.read_text(encoding="utf-8")))
            else:
                archive.write(path, name)
        for configuration in CONFIGURATIONS:
            for library in ("libgodot", "libgodot_camera"):
                built = bin_dir / f"{library}.ios.template_{configuration}.arm64.a"
                if not built.is_file():
                    continue
                framework = f"{library}.ios.{configuration}.xcframework"
                archive.writestr(f"{framework}/Info.plist", device_only((TEMPLATE / framework / "Info.plist").read_bytes()))
                archive.write(built, f"{framework}/{DEVICE}/{library}.a")
                packed.append(framework)
    return packed


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bin", type=Path, default=ROOT / "bin")
    parser.add_argument("--out", type=Path, default=ROOT / "bin" / "ios.zip")
    args = parser.parse_args()
    packed = pack(args.bin, args.out)
    if not any(name.startswith("libgodot.ios.") for name in packed):
        args.out.unlink()
        sys.exit(f"There is no libgodot.ios.template_*.arm64.a in {args.bin}. Build it first.")
    print(f"Packed {args.out} ({args.out.stat().st_size / 1048576:.0f} MB): {', '.join(packed)}")


if __name__ == "__main__":
    main()
