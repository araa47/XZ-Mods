#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Host verification for multi-drive USB hub browsing (music_hubs=1) under GCC ASan/UBSan.

Tests:
  1. test_hub_multi_drive.c (gating, single-drive compat, dual Samsung T5s, multi-partition dedup,
     hot-plug/unplug pinned slots, stale-mount quarantine, path normalization, disjoint hub IDs,
     B2B MODERN shell hub picker, Decks 1/2 plus_rows seam, CDJMODS matching-drive stem lookup,
     Decks 3/4 extra_cue_store root check, USB STOP multi-drive safe eject).
  2. Hub-drive Deck 3/4 playback and USB STOP release (real extra_player.c + ram/extra.c).

Usage:
  python3 source/xdj-xz-toolkit/mods/tests/verify_hub_multi_drive.py [--out DIR]
"""
import argparse
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "shell"))
from shell_sources import SHELL_SOURCES


def run_suite(out: Path) -> None:
    flags = [
        "gcc", "-std=gnu11", "-O1", "-g", "-UNDEBUG",
        "-Wall", "-Wextra", "-Werror",
        "-Wno-misleading-indentation", "-Wno-format-truncation",
        "-pthread",
        "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
        "-I" + str(ROOT),
        "-I" + str(ROOT / "audio"),
        "-I" + str(ROOT / "ram"),
    ]
    sources = [
        ROOT / "tests/test_hub_multi_drive.c",
        ROOT / "shell_runtime_core.c",
        ROOT / "shell_analysis.c",
        ROOT / "plus_rows.c",
        ROOT / "extra_cue_store.c",
        ROOT / "usb_release.c",
        ROOT / "audio/overcue_file.c",
        ROOT / "audio/stem_decode.c",
        ROOT / "audio/stem_media.c",
        ROOT / "audio/stem_mp3.c",
        ROOT / "audio/vendor/sha256/sha256.c",
        ROOT / "audio/vendor/miniz/miniz_tinfl.c",
        ROOT / "ui/layered_wave_source.c",
        ROOT / "ui/layered_wave.c",
        *(ROOT / "shell" / s for s in SHELL_SOURCES),
    ]
    objs = []
    for src in sources:
        obj = out / (src.relative_to(ROOT).as_posix().replace("/", "_") + ".o")
        extra = []
        if src.name == "usb_release.c":
            extra.append("-DXZ_USB_RELEASE_NO_RUNTIME")
        if "vendor/" in src.as_posix() or src.name == "stem_decode.c":
            extra += ["-Wno-unused-function", "-Wno-sign-compare", "-Wno-unused-parameter", "-Wno-type-limits"]
        subprocess.run([*flags, *extra, "-c", str(src), "-o", str(obj)], check=True)
        objs.append(str(obj))
    exe = out / "test-hub-multi-drive"
    subprocess.run([*flags, *objs, "-lm", "-o", str(exe)], check=True)
    work = out / "work"
    subprocess.run([str(exe), str(work)], check=True)

    # Part 2: Real extra_player.c + ram/extra.c hub-drive playback & USB STOP release under ASan/UBSan.
    wav = out / "reference.wav"
    with wave.open(str(wav), "wb") as wf:
        wf.setparams((2, 2, 44100, 0, "NONE", "not compressed"))
        data = bytearray()
        for n in range(44100 * 8):
            t = n / 44100.0
            data.extend(struct.pack(
                "<hh",
                round(12000 * math.sin(2 * math.pi * (220 * t + 25 * t * t))),
                round(10000 * math.sin(2 * math.pi * 337 * t)),
            ))
        wf.writeframes(data)
    xp_flags = [
        "gcc", "-std=c11", "-O1", "-g", "-UNDEBUG",
        "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation",
        "-pthread", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
        "-DXZ_XP_TEST_RENDER_HOOK",
        "-I" + str(ROOT / "ram"), "-I" + str(ROOT),
    ]
    xp_units = [
        "ram/budget.c", "ram/cache.c", "ram/file.c", "ram/extra.c",
        "audio/stem_media.c", "audio/stem_mp3.c", "audio/stem_decode.c",
        "tests/ram_player_engine.c", "key/keyshift.c", "key/music.c", "key/control.c",
        "deck_select.c", "anlz_extra.c", "shell_analysis.c",
        "ui/layered_wave_source.c", "ui/layered_wave.c",
    ]
    xp_objs = []
    for name in xp_units:
        obj = out / ("xp_" + name.replace("/", "_") + ".o")
        subprocess.run([*xp_flags, "-c", str(ROOT / name), "-o", str(obj)], check=True)
        xp_objs.append(str(obj))
    xp_exe = out / "test-hub-extra-decks"
    subprocess.run([*xp_flags, str(ROOT / "tests/test_hub_extra_decks.c"), *xp_objs, "-lm", "-o", str(xp_exe)], check=True)
    xp_work = out / "xp_work"
    (xp_work / "anlz").mkdir(parents=True, exist_ok=True)
    subprocess.run([str(xp_exe), str(xp_work), str(wav)], check=True)
    print("PASS verify_hub_multi_drive (all 10 multi-drive USB hub tests under ASan/UBSan)")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", type=Path)
    a = p.parse_args()
    if a.out:
        out = a.out.resolve()
        if out.exists():
            shutil.rmtree(out)
        out.mkdir(parents=True)
        run_suite(out)
    else:
        with tempfile.TemporaryDirectory(prefix="xz-hub-multi-drive-") as tmp:
            run_suite(Path(tmp))


if __name__ == "__main__":
    main()
