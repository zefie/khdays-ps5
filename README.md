# 358/2 Days for PS5

**KINGDOM HEARTS 358/2 Days running natively on a jailbroken PS5**, built on
[Yokimitsuro's khdays-port](https://github.com/Yokimitsuro/khdays-port) and forked from
[sonofskywalker3's Android version](https://github.com/sonofskywalker3/khdays-358-android). It also
builds for x86-64 Linux.

The game is the [decompilation](https://github.com/Yokimitsuro/khdays-decomp)'s C compiled for the
console, not an emulator. This fork adds the PS5 and Linux platform code; see [Credits](#credits) for
everyone whose work it stands on.

> [!IMPORTANT]
> This repository contains no ROM or extracted game data. You need your own legally obtained copy of
> the game.

> [!WARNING]
> This is a work in progress and may have bugs.

## What you need

- A jailbroken PS5 that can run homebrew. It has been tested on firmware 14.10 only.
- ShadowMountPlus, which puts the game on the home screen.
- Your own European or North American copy of KINGDOM HEARTS 358/2 Days, as an `.nds` file.

## Installing

1. Download `PPSA93289.zip` from the [latest release](https://github.com/zefie/khdays-ps5/releases/latest)
   and unzip it.
2. Copy the `PPSA93289` folder to `/data/homebrew/` on the console, for example over FTP.
3. Copy your `.nds` file into `/data/homebrew/PPSA93289/`, next to `eboot.bin`.
4. Start ShadowMountPlus, then open **Kingdom Hearts 358/2 Days** from the home screen.

The first start checks your ROM, prepares the game's data from it and compiles the shaders, with a progress
bar for each. Later starts skip this.

**If it asks for your copy of the game**, the `.nds` isn't in the title's folder. **If it says the file isn't a
complete European or American copy**, the ROM is another release, or is trimmed, patched or damaged.

## Updating

Copy the new release's files over the old ones, and don't delete the folder first: your saves are in it.

## Controls

By default the buttons follow the DS's layout by position:

| DualSense | Nintendo DS |
|---|---|
| Circle / Cross / Triangle / Square | A / B / X / Y |
| L1 / R1 | L / R |
| D-pad or left stick | D-pad |
| Options | START |
| Touch pad button | SELECT |
| L3 | The port's settings |

The settings menu changes the buttons, language, video and sound, and has extras such as an analog camera
on the right stick, analog movement and a Kingdom Hearts II button layout. The original port's
[README](https://github.com/Yokimitsuro/khdays-port#controls) describes them all.

## Saves

Everything is in the title's folder, `/data/homebrew/PPSA93289/`:

| Path | What it is |
|---|---|
| `saves/khdays.sav` | Your save, in the DS's own format, so a raw save from a DS or an emulator can be copied in |
| `saves/settings.ini` | Your settings |
| `saves/pipeline-cache.bin` | The compiled shaders; delete it to compile them again |
| `data/extracted/` | The game's data; delete it to make it from the ROM again |

**Deleting the title's folder deletes your saves.** Copy `saves/` somewhere else first.

## Known limits

HD packs, mods and multiplayer come from the original port and have not been tested on the PS5.

## Reporting problems

- On the PS5: [issues here](https://github.com/zefie/khdays-ps5/issues). Say what happened, what you
  were doing and your firmware. Turning on **Session log** in the settings writes a log to `saves/logs/`.
- If it also happens in the PC version: [the original port's issues](https://github.com/Yokimitsuro/khdays-port/issues).

## Building from source

See [`docs/PS5.md`](docs/PS5.md), which also covers the x86-64 Linux build.

## Credits

This repository adds the PS5 and x86-64 Linux ports. The game running natively is the work of the
projects it is built on:

- [Yokimitsuro](https://github.com/Yokimitsuro) and the contributors of
  [`khdays-port`](https://github.com/Yokimitsuro/khdays-port), the original PC port, and
  [`khdays-decomp`](https://github.com/Yokimitsuro/khdays-decomp), the decompilation it compiles.
- [sonofskywalker3](https://github.com/sonofskywalker3) and the contributors of
  [`khdays-358-android`](https://github.com/sonofskywalker3/khdays-358-android), the Android
  version this repository is forked from.
- [fildicio](https://github.com/fildicio), who makes the Nintendo Switch port
  [`kh358-nx`](https://github.com/fildicio/kh358-nx): the fix for the game stopping when
  Pete catches Roxas in Agrabah, the faster wide-screen HUD, HD text that stays HD when the
  game reuses a text box, and several crash fixes.

The PS5 version also uses:

- [ps5-payload-dev](https://github.com/ps5-payload-dev), by John Törnblom and contributors: the
  [payload SDK](https://github.com/ps5-payload-dev/sdk), the
  [PacBrew packages](https://github.com/ps5-payload-dev/pacbrew-repo), and the
  [SDL2 backend](https://github.com/ps5-payload-dev/SDL) that the SDL3 video, sound, pad and file
  drivers here are adapted from.
- [mihawk-99](https://github.com/mihawk-99)'s
  [`PS5_Vulkan`](https://github.com/mihawk-99/PS5_Vulkan): the Vulkan driver, startup code and
  packaging tools of the home screen title.
- [BlackBearReloaded](https://github.com/blackbearreloaded)'s
  [`ps5-native-app-boilerplate`](https://github.com/blackbearreloaded/ps5-native-app-boilerplate): the
  clean-room `libc.prx` in the title, and the base of PS5_Vulkan's packaging tools.
- [Mesa](https://www.mesa3d.org/), whose RADV is that Vulkan driver.
- [`smw-ps5`](https://github.com/thesmokesession-bit/smw-ps5), for the build environment, and
  [`sm64-ps5`](https://github.com/Rufidj/sm64-ps5), a reference for starting the graphics library.

The other libraries and their licences are in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

## License

This repository's own code is under the [MIT License](LICENSE). The PS5 download also contains
GPL-3.0-or-later code from PS5_Vulkan and ps5-native-app-boilerplate, so it is distributed under the GPL-3.0; its
source is this repository and the projects linked above.

This is an unofficial fan project, not affiliated with or endorsed by the game's rights holders.
