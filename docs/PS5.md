# The PS5 port: state and next steps

Status on 2026-12-26: runs on a PS5 (firmware 14.10) as a home screen title, and plays on x86-64 Linux.
No ROM or game data is in the repository: `data/`, `build/`, `saves/` and
`*.nds` are ignored, and data is extracted from the user's own ROM. The compiled program does contain code
derived from the decompilation.

## Build

Clone with `git clone --recursive https://github.com/zefie/khdays-ps5.git`, for the decompilation's submodule.

    python3 port/tools/build_ps5.py --rom GAME.nds        # both console folders, in build/ps5/
    python3 port/tools/build_ps5.py --linux --rom GAME.nds # build/port/obj-linux/khdays-native, run from the root
    ... --skip-prepare                                     # the sources in build/port/gen-ps5 are already made

Needs Python 3.11 or later with `pycparser`, `numpy` and `Pillow`, `/opt/ps5-payload-sdk` (or `PS5_PAYLOAD_SDK`),
clang, cmake and ninja. The SDK must be recent enough for the
console's firmware (its crt has a firmware table). The first run downloads PacBrew v0.41.1 for `libvulkan.so.1`.
After editing a driver in `port/third_party/sdl/ps5`, delete `build/port/obj-ps5/_deps/sdl3-src` and
`sdl3-subbuild`; the build does not notice the edit otherwise.

## The parts

- `port/cmake/ps5.cmake`: toolchain, calling clang directly (the SDK's wrapper is slow over 25,000 files).
- `port/tools/references/preprocess.py`: clang in place of MSVC's preprocessor off Windows.
- `port/host/app/context_x86_64.S`: the threads' switch (the console refuses ucontext).
- `port/host/posix/ps5.c`: working folder, `log.txt`, notifications, `environment.txt` (NAME=value lines).
- `port/host/posix/registers.h`: registers in a signal's frame, for both layouts seen on the PS5.
- `port/runtime/core/memory_posix.c`: the heaps' 1.5 GB committed on first touch
  (`KHDAYS_HEAPS_ON_DEMAND=1` does the same on Linux).
- `port/third_party/sdl/ps5`, `ps5.patch`: SDL3 video (Vulkan through RADV, or a window surface drawn by the CPU
  through VideoOut), audio, pad and file drivers.
- `port/tools/ps5_test`: the console test.

The WebTV_NXT PS5 port was the reference for start, logging, crash and display on firmware 14.10.

## Tested on Linux (software Vulkan, no display, sound or pad)

- Story: title, New Game, opening movie, to the next day. Mission mode: a mission, movement, room changes.
  The game's reset back to the title. No crash; the longest run was just under three minutes. Combat not tested.
- 60 fps: the logic runs at about 30 and pictures are interpolated in between (on by default). With the CPU drawing,
  about 86 pictures a second in menus and 34 in the field, so 60 in the field is not shown yet.
- The console test's portable parts, its Vulkan part included.

## Not known

- Everything only the console can show: the SDL drivers, `shm_open` (a file is the fallback), memory on demand
  by signal, speed.

## Next

1. Copy `build/ps5/khdays-test` to `/data/homebrew/khdays-test`, start it from the patched websrv: colour bars, a
   moving box, about 60 fps, Cross for a tone, Options to end.
2. If that works, again with Triangle: Vulkan, red, green, blue for about 5 seconds. This is the step that could
   freeze the console. No other game open, USB drives unplugged, not in the same boot as the dumper.
3. Read its `log.txt`: the last line names the step it stopped at.
4. Only then `build/ps5/khdays` to `/data/homebrew/khdays`; its log is `log.txt` too.

## As home screen titles

Vulkan did not start under websrv on firmware 14.10: Sony's graphics library (AGC) refuses to initialise in websrv's
host app (`0x8a6c002f`, its memory is not at the address it expects). The memory, picture, pad and sound parts of the
console test did run there. `port/tools/build_ps5_title.py` packages the same objects as signed titles, with RADV
linked in. Both titles have run on a console.

    python3 port/tools/build_ps5.py --rom GAME.nds    # first, or after a change to the code
    python3 port/tools/build_ps5_title.py             # --test-only leaves the game out, --with-data adds data/extracted

| Title | Folder | Log |
|---|---|---|
| Console test | `build/ps5/PPSA99359` | `/data/homebrew/PPSA99359/log.txt`, else `/app0`, `/download0` or `/temp0` (a notification says which) |
| Game | `build/ps5/PPSA93289` | none; the settings' Session log, or `KHDAYS_LOG=1` in `environment.txt`, writes one to `saves/logs` |

The game's folder holds no game data. Put your own copy of the game, a European or American `.nds`, in
`/data/homebrew/PPSA93289/`: with no `data/extracted` there, the first start checks it and writes the data from it,
with a progress bar (`port/runtime/core/rom_import.cpp`); with no `.nds` it says so and waits for one. To make the
data again, delete `data/extracted`. The icon is still drawn from the data on the PC, when it is there.

The shaders are compiled at the first start, with a bar too (`port/host/render/first_start_notice.c`); deleting
`saves/pipeline-cache.bin` makes them again.

Copy the folder to `/data/homebrew/` and start ShadowMountPlus, which puts it on the home screen. The toolchain and
RADV archive are read from `build/deps/radv-title` (`--vulkan DIR` for another PS5_Vulkan checkout).
