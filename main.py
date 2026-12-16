#!/usr/bin/env python3
"""Entrypoint wrapper that launches the staged Katnista native executable."""

import os
import shutil
import subprocess
import sys
from pathlib import Path


def main() -> int:
    app_dir = Path(__file__).resolve().parent
    katnista_bin = app_dir / "stage" / "bin" / "katnista"
    if not katnista_bin.is_file():
        sys.stderr.write(f"ERROR: Katnista executable not found at {katnista_bin}\n")
        return 1

    env = os.environ.copy()
    env.setdefault("GSK_RENDERER", "cairo")
    schemas_dir = app_dir / "stage" / "share" / "glib-2.0" / "schemas"
    if schemas_dir.is_dir():
        env.setdefault("GSETTINGS_SCHEMA_DIR", str(schemas_dir))

    args = list(sys.argv[1:])
    is_screenshot = any(a == "--screenshot" or a.startswith("--screenshot=") for a in args)
    if is_screenshot and "--dummy" not in args and not any(
        a.startswith("--audio-backend") for a in args
    ):
        args = ["--dummy", *args]

    cmd = [str(katnista_bin), *args]

    # If running headless with no Wayland/X11 display, wrap with xvfb-run.
    if not env.get("DISPLAY") and not env.get("WAYLAND_DISPLAY"):
        xvfb = shutil.which("xvfb-run")
        if xvfb:
            cmd = [xvfb, "-a", "-s", "-screen 0 1280x800x24", *cmd]

    proc = subprocess.run(cmd, env=env)
    return proc.returncode


if __name__ == "__main__":
    raise SystemExit(main())
