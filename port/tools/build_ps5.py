#!/usr/bin/env python3
"""Build the port for the PS5 (or for x86-64 Linux, to work on it without the console).

  python3 port/tools/build_ps5.py [--linux] [--rom GAME.nds] [--jobs N] [--skip-prepare]

prepare.py turns the decompilation into the build's sources (build/port/gen-ps5, clang as its
preprocessor), then port/ is compiled with the PS5 payload SDK (PS5_PAYLOAD_SDK, else
/opt/ps5-payload-sdk) and put together in build/ps5/khdays, the folder to copy to the console:

  khdays.elf       the game's code, compiled; no game data
  libvulkan.so.1   Mesa's RADV for the console (PacBrew's ps5-payload-mesa), as it was released
  homebrew.js      its entry in websrv's launcher
  data/extracted   only with --rom: read from your own copy of the game

and build/ps5/khdays-test, a small program to run on the console before the game (tools/ps5_test): memory,
threads, a picture by the CPU, pad and sound, and the graphics card only when Triangle is pressed. Both write
log.txt in their folder.

Nothing of the game is in the repository or downloaded: with no --rom the folder has none, and the
extracted data is for the console of whoever owns the ROM (build/ and data/ are never committed).
"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GEN = ROOT / "build" / "port" / "gen-ps5"
DEPS = ROOT / "build" / "deps"
OUT = ROOT / "build" / "ps5" / "khdays"

PACBREW_VERSION = "v0.41.1"
PACBREW_URL = (
    f"https://github.com/ps5-payload-dev/pacbrew-repo/releases/download/{PACBREW_VERSION}/ps5-payload-dev.tar.gz"
)
PACBREW_SHA256 = "e811bc2e4676c5bb7f80a8fe928d2985dce599996a5ca6b54da3e72699287887"
VULKAN = "opt/ps5-payload-sdk/target/user/homebrew/lib/libvulkan.so.1.4.354"

TEST_JS = """// The console test's entry in websrv's launcher.
async function main() {
    return {
        mainText: "358/2 Days: console test",
        secondaryText: "Run this before the game",
        onclick: async () => ({path: window.workingDir + "/khdays-test.elf"})
    };
}
"""

HOMEBREW_JS = """// The port's entry in websrv's launcher (https://github.com/ps5-payload-dev/websrv).
async function main() {
    const folder = window.workingDir;
    return {
        mainText: "358/2 Days (native port)",
        secondaryText: "Needs data/extracted, made from your own copy of the game",
        onclick: async () => ({
            path: folder + "/khdays.elf",
            cwd: folder,
            args: [],
            env: {HOME: folder, LD_LIBRARY_PATH: folder}
        })
    };
}
"""


def run(command: list[str | Path], **options) -> None:
    subprocess.run([str(c) for c in command], check=True, **options)


def vulkan_driver() -> Path:
    """RADV for the console, from the pinned PacBrew release (its archive checked against its hash)."""
    driver = DEPS / f"libvulkan-{PACBREW_VERSION}.so.1"
    if driver.exists():
        return driver
    archive = DEPS / f"pacbrew-{PACBREW_VERSION}.tar.gz"
    DEPS.mkdir(parents=True, exist_ok=True)
    if not archive.exists():
        print(f"downloading {PACBREW_URL}", flush=True)
        partial = archive.with_suffix(".part")
        with urllib.request.urlopen(PACBREW_URL) as source, partial.open("wb") as target:
            shutil.copyfileobj(source, target)
        partial.rename(archive)
    with archive.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    if digest != PACBREW_SHA256:
        raise SystemExit(f"{archive} is not the pinned release (sha256 {digest}): delete it and run again")
    with tarfile.open(archive) as tar:
        member = next((m for m in tar if m.name.removeprefix("./") == VULKAN), None)
        source = tar.extractfile(member) if member else None
        if source is None:
            raise SystemExit(f"{archive} holds no {VULKAN}")
        partial = driver.with_suffix(".part")
        with source, partial.open("wb") as target:
            shutil.copyfileobj(source, target)
        partial.rename(driver)
    return driver


def build(linux: bool, jobs: int) -> Path:
    tree = ROOT / "build" / "port" / ("obj-linux" if linux else "obj-ps5")
    configure: list[str | Path] = [
        "cmake", "-S", ROOT / "port", "-B", tree, "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", f"-DKHDAYS_GEN={GEN}",
    ]  # fmt: skip
    if linux:
        # clang: the decomp's C is built with choices of its (-fms-extensions, -mms-bitfields...)
        configure += ["-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++"]
        configure += ["-DSDL_X11_XTEST=OFF", "-DSDL_X11_XSCRNSAVER=OFF"]
    else:
        configure += [f"-DCMAKE_TOOLCHAIN_FILE={ROOT / 'port' / 'cmake' / 'ps5.cmake'}"]
    run(configure)
    run(["cmake", "--build", tree, "--target", "khdays-native", "khdays-ps5-test", "--parallel", str(jobs)])
    return tree / ("khdays-native" if linux else "khdays.elf")


def extract(rom: Path) -> Path:
    """The game's data from the user's ROM (tools/extract_data.py, which checks which game it is)."""
    output = ROOT / "data" / "extracted"
    with rom.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    if not (output / digest[:16]).exists():
        run([sys.executable, ROOT / "tools" / "extract_data.py", rom], cwd=ROOT)
    return output


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--linux", action="store_true", help="an x86-64 Linux program instead, to test here")
    parser.add_argument("--rom", type=Path, help="your own copy of the game (.nds): its data is extracted")
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) * 2 // 3))
    parser.add_argument("--skip-prepare", action="store_true", help="build from the sources already prepared")
    args = parser.parse_args()
    if args.rom is not None and not args.rom.is_file():
        raise SystemExit(f"no ROM at {args.rom}")

    if not args.skip_prepare:
        # no routine called through a pointer for native plugins: none is loaded here
        run([sys.executable, ROOT / "port" / "tools" / "prepare.py", "--out", GEN, "--no-routes"])
    program = build(args.linux, args.jobs)
    data = extract(args.rom) if args.rom is not None else None
    if args.linux:
        print(f"built {program}\nrun it from {ROOT}, where data/extracted is")
        return 0

    OUT.mkdir(parents=True, exist_ok=True)
    shutil.copy2(program, OUT / "khdays.elf")
    shutil.copy2(vulkan_driver(), OUT / "libvulkan.so.1")
    (OUT / "homebrew.js").write_text(HOMEBREW_JS, encoding="utf-8")
    test = OUT.parent / "khdays-test"
    test.mkdir(parents=True, exist_ok=True)
    shutil.copy2(program.with_name("khdays-test.elf"), test / "khdays-test.elf")
    shutil.copy2(vulkan_driver(), test / "libvulkan.so.1")
    (test / "homebrew.js").write_text(TEST_JS, encoding="utf-8")
    if data is not None:
        shutil.copytree(data, OUT / "data" / "extracted", dirs_exist_ok=True)
    print(f"copy {test} to the console as /data/homebrew/khdays-test, and run it first")
    print(f"copy {OUT} to the console as /data/homebrew/khdays")
    if not (OUT / "data" / "extracted").exists():
        print("it has no game data yet: run again with --rom and your own copy of the game")
    return 0


if __name__ == "__main__":
    sys.exit(main())
