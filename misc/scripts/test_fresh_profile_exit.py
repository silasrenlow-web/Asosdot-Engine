#!/usr/bin/env python3
"""Check that the editor exits cleanly after importing an empty project on a brand new
profile. Without a doc cache the editor instantiates every class to read its default
values, so this is where a class that keeps resources past the servers shows up: as
errors from their destructors, leaked objects, or a segfault after everything else has
finished. Shaders built by those classes are compiled too, even headless.
  python misc/scripts/test_fresh_profile_exit.py --engine bin/asosdot.windows.editor.x86_64.console.exe"""

from __future__ import annotations

import argparse
import os
import subprocess
import tempfile
from pathlib import Path

FORBIDDEN = (
    "SHADER ERROR",
    'Parameter "RenderingServer::get_singleton()" is null',
    "used as default value for",
    "leaked at exit",
)


def import_once(engine: Path, work: Path) -> list[str]:
    project = work / "project"
    profile = work / "profile"
    project.mkdir()
    profile.mkdir()
    (project / "project.godot").write_text('config_version=5\n[application]\nconfig/name="Empty"\n', encoding="utf-8")
    environment = os.environ.copy()
    # Every place the editor looks for an existing profile: Windows, then Linux, then macOS.
    for name in ("APPDATA", "LOCALAPPDATA", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "HOME"):
        environment[name] = str(profile)
    result = subprocess.run(
        [str(engine), "--headless", "--path", str(project), "--import"],
        cwd=work,
        env=environment,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        timeout=300,
    )
    output = result.stdout.decode("utf-8", errors="replace")
    problems = [line.strip() for line in output.splitlines() if any(text in line for text in FORBIDDEN)]
    if result.returncode != 0:
        problems.insert(0, f"exit code {result.returncode}")
    return problems


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--temp-dir", type=Path)
    args = parser.parse_args()
    engine = args.engine.resolve()
    failed = 0
    for index in range(args.runs):
        with tempfile.TemporaryDirectory(prefix="asosdot-fresh-profile-", dir=args.temp_dir) as directory:
            problems = import_once(engine, Path(directory))
        print(("FAIL" if problems else "PASS") + f" run {index + 1} of {args.runs}", flush=True)
        for line in problems:
            print("  " + line)
        failed += bool(problems)
    if failed:
        raise SystemExit(f"FRESH_PROFILE_EXIT fails={failed}")
    print("FRESH_PROFILE_EXIT_TEST_OK", flush=True)


if __name__ == "__main__":
    main()
