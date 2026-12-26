#!/usr/bin/env python3
"""Package the PS5 build as home screen titles (after port/tools/build_ps5.py has built it).

  python3 port/tools/build_ps5_title.py [--test-only] [--with-data] [--vulkan DIR]

A payload runs in a copy of a system app, where 14.10's graphics library refuses Vulkan; a title of its own is
what other homebrew draws from. The same objects are linked again, the few that differ in a title compiled with
KHDAYS_PS5_TITLE, with Mesa's RADV inside the program (a title opens no library of its own), then converted and
signed as homebrew. Written to build/ps5:

  PPSA99359   the console test (tools/ps5_test)
  PPSA93289   the game, without its data: at its first start it makes that from the player's own ROM, a .nds put in
              its folder on the console (runtime/core/rom_import.cpp). --with-data: with data/extracted, from
              build/ps5/khdays, as before

Copy each folder to /data/homebrew; ShadowMountPlus puts it on the home screen. The console test writes
log.txt in its folder; the game keeps no log.

--vulkan: a PS5_Vulkan checkout with its SDK, RADV archive and tools built (https://github.com/mihawk-99/PS5_Vulkan).
Without it build/deps/radv-title, filled once from the docker image smw-ps5's docker/ folder makes.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import shlex
import shutil
import struct
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TREE = ROOT / "build" / "port" / "obj-ps5"
WORK = ROOT / "build" / "port" / "title-ps5"
OUT = ROOT / "build" / "ps5"
VULKAN = ROOT / "build" / "deps" / "radv-title"
IMAGE = "rush2-ps5-build:latest"
IMAGE_VULKAN = "/opt/ps5/PS5_Vulkan"
DEFINE = "-DKHDAYS_PS5_TITLE"
FLEXIBLE_MEMORY = 1 << 30

# compiled again with DEFINE
AGAIN = ("port/host/posix/ps5.c", "port/host/posix/ps5_paths.c", "port/runtime/core/memory_posix.c")
VIDEO = "SDL_ps5video.c"
WRAPS = (
    "fopen freopen open opendir stat lstat statvfs mkdir unlink remove rename truncate realpath getcwd access chdir "
    "getenv setenv unsetenv putenv dlopen dlsym dlclose dlerror sceAgcInit"
).split()
# modules a title is not given: an import only their stubs have is null when it runs
NOT_LOADED = ("libkernel_sys.so", "libkernel_web.so", "libScePosixForWebKit.so")

# outside the store's numbers: the console looks a title up online by its ID and shows the name and art it finds
TITLES = {
    "khdays-ps5-test": ("khdays-test.elf", "PPSA99359", "358/2 Days: console test", "TEST"),
    "khdays-native": ("khdays.elf", "PPSA93289", "Kingdom Hearts 358/2 Days", "358/2"),
}

LAYOUT = """PROVIDE_HIDDEN(__image_start = ADDR(.text));
PROVIDE_HIDDEN(__text_start = ADDR(.text));
PROVIDE_HIDDEN(__text_end = ADDR(.text) + SIZEOF(.text));
PROVIDE_HIDDEN(__start_khrt = ADDR(.text));
PROVIDE_HIDDEN(__stop_khrt = ADDR(.text));
/* SDL's note of the libraries it may open, which a title cannot: left in, it lands among the writable data and the
 * converter stretches the read-only segment over that */
SECTIONS { /DISCARD/ : { *(.note.dlopen) } }
"""


def run(command: list, **options) -> subprocess.CompletedProcess:
    return subprocess.run([str(c) for c in command], check=True, **options)


def vulkan_tools(given: Path | None) -> Path:
    if given is not None:
        return given.resolve()
    if not (VULKAN / ".deps/native/radv-release/lib/libvulkan_radeon.ps5.a").exists():
        VULKAN.mkdir(parents=True, exist_ok=True)
        archive = WORK / "vulkan.tar"
        with archive.open("wb") as stream:
            run(["docker", "run", "--rm", "--network", "none", IMAGE, "tar", "-C", IMAGE_VULKAN, "--exclude=.git",
                 "-cf", "-", "."], stdout=stream)  # fmt: skip
        run(["tar", "xf", archive, "-C", VULKAN])
        archive.unlink()
    return VULKAN


def compile_commands() -> dict[str, tuple[list[str], str]]:
    """Every source's command in the payload's build tree."""
    text = subprocess.run(["ninja", "-C", str(TREE), "-t", "compdb"], check=True, capture_output=True, text=True).stdout
    return {e["output"]: (e["command"], e["directory"], e["file"]) for e in json.loads(text[text.index("[") :])}


def compile_again(entry: tuple, output: Path, title: str) -> Path:
    command, directory, _ = entry
    words = shlex.split(command)
    words[words.index("-o") + 1] = str(output)
    for flag in ("-MF", "-MT"):
        if flag in words:
            at = words.index(flag)
            del words[at : at + 2]
    words = [w for w in words if w != "-MD"]
    log = ["-DKHDAYS_PS5_TITLE_LOG"] if title == TITLES["khdays-ps5-test"][1] else []  # the game keeps none
    run([*words, DEFINE, f'-DKHDAYS_PS5_TITLE_ID="{title}"', *log], cwd=directory)
    return output


def link_inputs(program: str) -> tuple[list[str], list[str]]:
    """The payload's own objects and archives, from its link in build.ninja."""
    text = (TREE / "build.ninja").read_text(encoding="utf-8")
    start = text.index(f"\nbuild {program}:") + 1
    edge = text[start : text.index("\n\n", start)].split("\n")
    objects = [w for w in edge[0].split() if w.endswith(".o")]
    libraries = next(line for line in edge if line.startswith("  LINK_LIBRARIES")).split("=", 1)[1].split()
    archives = list(dict.fromkeys(w for w in libraries if w.endswith(".a") and not w.startswith("/")))
    return objects, archives


def recipe(vulkan: Path, sdk: Path) -> dict[str, list[str]]:
    """RADV's own link recipe (its tools/radv-link.sh)."""
    script = f"""set -e; source {shlex.quote(str(vulkan / "tools/radv-link.sh"))}
radv_link_recipe "$1" "$2" "$3"
printf '%s\\n' "${{radv_linker_script[@]}}" --- "${{radv_link_flags[@]}}" --- "${{radv_link_inputs[@]}}" """
    text = subprocess.run(
        ["bash", "-c", script, "-", vulkan, sdk, vulkan / ".deps/native/radv-release/lib/libvulkan_radeon.ps5.a"],
        check=True, capture_output=True, text=True, env={**os.environ, "PS5_CLANG": "clang-18"},
    ).stdout  # fmt: skip
    script_part, flags, inputs = text.split("---\n")
    return {"script": script_part.split("\n")[:-1], "flags": flags.split("\n")[:-1], "inputs": inputs.split()}


def startup(vulkan: Path, sdk: Path) -> tuple[list[Path], list[Path]]:
    """The title's startup code, and stubs of the two graphics modules."""
    environment = {**os.environ, "PS5_PAYLOAD_SDK": str(sdk)}
    compiler = ["sh", vulkan / "tooling/prospero-clang18", "-O2"]
    objects, stubs = [], []
    for name in ("app_crt", "app_cpp_runtime"):
        objects.append(WORK / f"{name}.o")
        run([*compiler, "-std=c++20", "-fno-exceptions", "-fno-rtti", "-c",
             vulkan / f"tooling/native/{name}.cpp", "-o", objects[-1]], env=environment)  # fmt: skip
    objects.append(WORK / "ps5_title.o")
    run([*compiler, "-std=gnu11", "-Wall", "-Wextra", DEFINE, "-c", ROOT / "port/host/posix/ps5_title.c", "-o",
         objects[-1]], env=environment)  # fmt: skip
    for module, source in (("libSceAgc", "agc_canary"), ("libSceAgcDriver", "agc_driver_canary")):
        part = WORK / f"{module}.o"
        stubs.append(WORK / f"{module}.so")
        run([*compiler, "-std=c11", "-fPIC", "-c", vulkan / f"vendor/ps5/sdk/stubs/{source}_link_stub.c", "-o", part],
            env=environment)  # fmt: skip
        run([sdk / "bin/prospero-lld", "--shared", "-soname", f"{module}.prx", "-o", stubs[-1], part])
    return objects, stubs


def symbols(nm: Path, file: Path, *options: str) -> set[str]:
    text = subprocess.run([str(nm), "-D", *options, str(file)], check=True, capture_output=True, text=True).stdout
    return {line.split()[-1].split("@")[0] for line in text.splitlines() if line.strip()}


def title_screens(data: Path) -> tuple:
    """The game's two title pictures from its own files (ttl.p2, entry 1): the characters and the logo."""
    import sys

    import numpy as np
    from PIL import Image

    sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools" / "hd")]
    import save_screen

    pack = save_screen.d2kp(save_screen.p2_entry(data / "nitrofs/ttl/ttl.p2", 1))
    pictures = []
    for graphics, screen in ((1, 3), (3, 7)):
        tiles, _ = save_screen.tiles(pack[b"RGCN"][graphics])
        colours = np.array(save_screen.palette(pack[b"RLCN"][graphics])[0], np.uint8)
        cells = np.frombuffer(pack[b"RCSN"][screen], "<u2", 32 * 24, 0x24)
        picture = np.zeros((192, 256, 3), np.uint8)
        for k, cell in enumerate(cells):
            tile = tiles[cell & 0x3FF].reshape(8, 8)
            tile = tile[:, ::-1] if cell & 0x400 else tile
            tile = tile[::-1] if cell & 0x800 else tile
            y, x = k // 32 * 8, k % 32 * 8
            picture[y : y + 8, x : x + 8] = colours[tile]
        pictures.append(Image.fromarray(picture))
    return tuple(pictures)


def icon(path: Path, text: str, data: Path | None) -> None:
    """The home screen's picture: the title's characters over its logo, or `text` where the game's files are not."""
    from PIL import Image, ImageChops, ImageDraw, ImageFont

    if data is None:
        picture = Image.new("RGB", (512, 512), (16, 24, 48))
        draw = ImageDraw.Draw(picture)
        draw.rectangle((24, 24, 487, 487), outline=(255, 192, 0), width=6)
        draw.text((256, 230), text, font=ImageFont.load_default(130), fill=(255, 255, 255), anchor="mm")
        draw.text((256, 350), "Days", font=ImageFont.load_default(80), fill=(255, 192, 0), anchor="mm")
        picture.save(path)
        return
    characters, logo = title_screens(data)
    big = Image.Resampling.LANCZOS
    picture = Image.new("RGB", (512, 512), (255, 255, 255))
    art = characters.crop((20, 0, 256, 179)).resize((512, 388), big)  # without the copyright line
    fade = Image.new("L", art.size, 255)
    draw = ImageDraw.Draw(fade)
    for y in range(290, 388):  # into the white the logo stands on
        draw.line((0, y, 511, y), fill=255 * (387 - y) // 97)
    picture.paste(art, (0, 0), fade)
    ImageDraw.Draw(logo).rectangle((136, 128, 255, 191), fill=(255, 255, 255))  # the castle's corner
    logo = logo.crop((32, 45, 228, 128)).resize((496, 210), big)
    picture.paste(ImageChops.multiply(picture.crop((8, 296, 504, 506)), logo), (8, 296))
    picture.save(path)


def check_segments(title: str, eboot: Path) -> None:
    """Stops at segments the console could not map: over one another, or off the page their bytes in the file are on."""
    data = eboot.read_bytes()
    first, count = struct.unpack_from("<Q", data, 32)[0], struct.unpack_from("<H", data, 56)[0]
    end = 0
    for i in range(count):
        kind, _, offset, address, _, _, size, _ = struct.unpack_from("<IIQQQQQQ", data, first + i * 56)
        if kind == 1:  # PT_LOAD
            if address < end or offset % 0x4000 != address % 0x4000:
                raise SystemExit(f"{title}: the segment at {address:#x} cannot be mapped (the one before ends at {end:#x})")
            end = address + size


def parameters(title: str, name: str) -> dict:
    return {
        "ageLevel": {"default": 0},
        "applicationCategoryType": 0,
        "applicationDrmType": "free",
        "attribute": 0,
        "attribute2": 0,
        "attribute3": 0,
        "conceptId": title[4:],
        "contentBadgeType": 1,
        "contentId": f"UP0000-{title}_00-KHDAYSNATIVE0000",
        "contentVersion": "01.000.000",
        "downloadDataSize": 256,
        "gameIntent": {"permittedIntents": [{"intentType": "launchActivity"}]},
        "kernel": {"flexibleMemorySize": FLEXIBLE_MEMORY},
        "localizedParameters": {"defaultLanguage": "en-US", "en-US": {"titleName": name}},
        "masterVersion": "01.00",
        "pubtools": {"creationDate": "2026-12-25 00:00:00", "toolVersion": "2.00"},
        "requiredSystemSoftwareVersion": "0x0000000000000000",
        "sdkVersion": "0x0000000000000000",
        "titleId": title,
        "versionFileUri": "",
    }


def package(target: str, vulkan: Path, sdk: Path, common: dict) -> Path:
    program, title, name, label = TITLES[target]
    objects, archives = link_inputs(program)
    commands = common["commands"]
    work = WORK / title
    work.mkdir(parents=True, exist_ok=True)
    again = [*AGAIN, "port/tools/ps5_test/ps5_test.c"]
    inputs: list[str] = []
    for item in objects:
        source = Path(commands[item][2]) if item in commands else Path()
        if any(str(source).endswith(a) for a in again):
            inputs.append(str(compile_again(commands[item], work / (source.name + ".o"), title)))
        else:
            inputs.append(str(TREE / item))
    video = next(e for o, e in commands.items() if o.startswith("_deps/sdl3-build/") and e[2].endswith(VIDEO))
    inputs.append(str(compile_again(video, work / (VIDEO + ".o"), title)))  # before SDL's archive, which has the payload's
    inputs += [str(TREE / a) for a in archives]
    (work / "layout.ld").write_text(LAYOUT, encoding="utf-8")
    (work / "inputs.rsp").write_text("\n".join(f'"{i}"' for i in inputs), encoding="utf-8")
    (work / "local.map").write_text("{ local: *; };\n", encoding="utf-8")

    radv = common["recipe"]
    flags = list(radv["flags"])
    at = flags.index("--version-script")
    del flags[at : at + 2]  # ours leaves every symbol local
    linked = work / "title.elf"
    run([sdk / "bin/prospero-lld", *radv["script"], "--eh-frame-hdr", "--allow-multiple-definition", *flags,
         *[f"--wrap={w}" for w in WRAPS], "--version-script", work / "local.map", "--exclude-libs=ALL",
         "--no-dependent-libraries", "-e", "_start", "-Map", work / "title.map", "-o", linked, *common["startup"],
         work / "layout.ld", "--start-group", f"@{work / 'inputs.rsp'}", "--end-group", *common["stubs"],
         *radv["inputs"], "--as-needed",
         *[p for p in sorted((sdk / "target/lib").glob("*.so")) if p.name not in NOT_LOADED]])  # fmt: skip
    # LAYOUT gives the plugins' table of routines (runtime/plugins/engine.c) empty bounds, as build_ps5.py prepares
    # the game --no-routes: with a real table those bounds would hide it
    if any(line.split()[-1:] == ["khrt"] for line in (work / "title.map").read_text(encoding="utf-8").splitlines()):
        raise SystemExit(f"{title}: has a khrt section, which LAYOUT's empty bounds would hide")
    missing = symbols(sdk / "bin/llvm-nm", linked, "--undefined-only") - common["exports"]
    if missing:
        raise SystemExit(f"{title}: imports nothing a title loads has: {' '.join(sorted(missing))}")

    tool = vulkan / "build/host/ps5-native-tool"
    eboot = work / "eboot.elf"
    stubs = [word for stub in common["stubs"] for word in ("--stub", stub)]
    run([tool, "link", "--in", linked, "--out", eboot, "--stub-dir", sdk / "target/lib", *stubs, "--module-sdk",
         "0x02000009", "--companion-sdk", "0x08050001", "--file-name", "eboot.elf"])  # fmt: skip
    check_segments(title, eboot)
    folder = OUT / title
    (folder / "sce_sys").mkdir(parents=True, exist_ok=True)
    (folder / "sce_module").mkdir(exist_ok=True)
    run([tool, "self", "--sign", "--in", eboot, "--out", folder / "eboot.bin", "--magic", "0x1D3D154F"])
    run([tool, "self", "--inspect", "--file", folder / "eboot.bin"])
    shutil.copy2(vulkan / "runtime/libc.prx", folder / "sce_module/libc.prx")
    (folder / "sce_sys/param.json").write_text(json.dumps(parameters(title, name), indent=2) + "\n", encoding="utf-8")
    data = OUT / "khdays" / "data"
    extracted = sorted(data.glob("extracted/*/nitrofs/ttl/ttl.p2")) if target == "khdays-native" else []
    icon(folder / "sce_sys/icon0.png", label, extracted[0].parents[2] if extracted else None)
    if target == "khdays-native" and common["with_data"]:
        if not data.exists():
            raise SystemExit(f"{title}: no {data} (port/tools/build_ps5.py --rom GAME.nds makes it)")
        shutil.copytree(data, folder / "data", dirs_exist_ok=True)
    elif (folder / "data").exists():
        print(f"{folder / 'data'} is there from an earlier --with-data: the game would use it, not the ROM")
    return folder


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--test-only", action="store_true", help="the console test alone")
    parser.add_argument("--with-data", action="store_true", help="put the extracted data in the game's folder")
    parser.add_argument("--vulkan", type=Path, help="a built PS5_Vulkan checkout")
    args = parser.parse_args()
    WORK.mkdir(parents=True, exist_ok=True)
    vulkan = vulkan_tools(args.vulkan)
    sdk = vulkan / ".deps/native/ps5-payload-sdk"
    objects, stubs = startup(vulkan, sdk)
    exports: set[str] = set()
    for library in [*(sdk / "target/lib").glob("*.so"), *stubs]:
        if library.name not in NOT_LOADED:
            exports |= symbols(sdk / "bin/llvm-nm", library, "--defined-only")
    common = {
        "commands": compile_commands(),
        "recipe": recipe(vulkan, sdk),
        "startup": objects,
        "stubs": stubs,
        "exports": exports,
        "with_data": args.with_data,
    }
    targets = ["khdays-ps5-test"] if args.test_only else list(TITLES)
    with concurrent.futures.ThreadPoolExecutor() as pool:
        for folder in pool.map(lambda target: package(target, vulkan, sdk, common), targets):
            print(f"copy {folder} to the console as /data/homebrew/{folder.name}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
