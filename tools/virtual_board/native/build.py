#!/usr/bin/env python3
"""Build a host library from the selected STM32 firmware checkout."""

import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent


def replace_once(text: str, pattern: str, replacement: str) -> str:
    result, count = re.subn(pattern, replacement, text, flags=re.MULTILINE)
    if count != 1:
        raise ValueError(f"Unrecognized firmware flash interface: {pattern}")
    return result


def build(firmware: Path, output: Path, version: str | None) -> None:
    firmware = firmware.resolve()
    output = output.resolve()
    src = firmware / "app/src"
    include = firmware / "app/include"
    shared = firmware / "shared"
    mocks = firmware / "app/test/mocks"
    if version is None:
        version = os.environ.get("FW_VERSION")
    if version is None:
        result = subprocess.run(
            ["git", "describe", "--tags", "--always", "--dirty"],
            cwd=firmware, capture_output=True, text=True,
        )
        version = result.stdout.strip() if result.returncode == 0 else "unknown"
    if not re.fullmatch(r"[a-zA-Z0-9_.+\-]+", version):
        raise ValueError(f"Invalid firmware version: {version!r}")

    # The source code still owns persistence. Redirect its flash-slot address
    # macro to host memory and widen the address local to avoid LP64 truncation.
    # No selected checkout files are modified.
    with tempfile.TemporaryDirectory(prefix="drdro-native-") as name:
        generated = Path(name)
        settings = replace_once(
            (shared / "Settings.h").read_text(),
            r"^#define SETTINGS_SLOT_BASE\(n\)[^\n]*$",
            "uintptr_t sim_slot_address(int slot);\n"
            "#define SETTINGS_SLOT_BASE(n) sim_slot_address(n)",
        )
        (generated / "Settings.h").write_text(settings)
        store = replace_once(
            (src / "SettingsStore.c").read_text(),
            r"\buint32_t (base\s*=\s*SETTINGS_SLOT_BASE\(slot\))",
            r"uintptr_t \1",
        )
        (generated / "SettingsStore.c").write_text(store)

        # Include the genuine state machine only on firmware where it exists.
        spindle_sources = [src / "Spindle.c", src / "SpindleOutput.c"]
        has_spindle = all(path.is_file() for path in spindle_sources)
        follow_sources = [src / "FollowError.c", src / "FollowMonitor.c"]
        has_follow = all(path.is_file() for path in follow_sources)
        has_row = (include / "RowControl.h").is_file()
        # Before the servo-cycles fix, RampsStart() itself started TIM9.
        has_start_motion = "RampsStartMotion" in (include / "Ramps.h").read_text()
        sources = [HERE / "adapter.c", generated / "SettingsStore.c"]
        if has_spindle:
            sources.extend(spindle_sources)
        if has_follow:
            sources.extend(follow_sources)

        output.parent.mkdir(parents=True, exist_ok=True)
        command = [
            *shlex.split(os.environ.get("CC", "cc")),
            "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Wno-missing-field-initializers",
            "-fPIC", "-shared", "-fno-strict-aliasing", "-fwrapv",  # int32 wraps, as on ARM
            "-Wl,--no-undefined", "-include", str(HERE / "host_hal.h"),
            f'-DFW_VERSION="{version}"',
            f"-DSIM_HAS_SPINDLE={int(has_spindle)}",
            f"-DSIM_HAS_FOLLOW={int(has_follow)}",
            f"-DSIM_HAS_ROW={int(has_row)}",
            f"-DSIM_HAS_START_MOTION={int(has_start_motion)}",
            *[f"-I{path}" for path in (HERE, generated, mocks, include, shared, src)],
            *map(str, sources),
            "-o", str(output), "-lm",
        ]
        subprocess.run(command, check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firmware", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--version", help="override the firmware version response")
    args = parser.parse_args()
    build(args.firmware, args.output, args.version)
