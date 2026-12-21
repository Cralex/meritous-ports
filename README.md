# Meritous ports

[Meritous](https://libregamewiki.org/Meritous) is a top-down dungeon action game by Lancer-X/ASCEAI (2008), released under the GNU GPL. This repository ports it to systems that SDL 1.2 doesn't reach.

> **About these ports:** the code for every port was written by AI (Anthropic's Claude). Each port was first tested by scripts that play it unattended in an emulator. Testing by people playing the ports is ongoing.

| System | Directory | Tested in | Output |
|---|---|---|---|
| MS-DOS | [`ports/dos`](ports/dos/README.md) | DOSBox-X | `MERITOUS.EXE` and its data |
| Sega Dreamcast | [`ports/dreamcast`](ports/dreamcast/README.md) | Flycast | a `.cdi` disc image |
| Classic Mac OS (PowerPC, Mac OS 7.6 to 9.2) | [`ports/macos`](ports/macos/README.md) | QEMU, Infinite Mac | an HFS disk image |
| Nintendo GameCube | [`ports/gamecube`](ports/gamecube/README.md) | Dolphin | a `.dol` |
| Nintendo Wii (Homebrew Channel) | [`ports/wii`](ports/wii/README.md) | Dolphin | an `apps/meritous` folder |
| Sony PlayStation 2 | [`ports/ps2`](ports/ps2/README.md) | PCSX2 | a `.elf` |
| Nintendo 64 with the Expansion Pak (experimental) | [`ports/n64`](ports/n64/README.md) | ares, RetroArch | three `.z64` ROMs: saving in SRAM or FlashRAM, and one for emulators that can't run libdragon's RSP code |
| Nintendo DSi and 3DS, in DSi mode (experimental) | [`ports/nds`](ports/nds/README.md) | melonDS | a `.nds` |

None has been tried on real hardware yet.

The game code in `src/` is shared with the original SDL version, which the top-level `Makefile` still builds. Each port supplies the SDL 1.2, SDL_image and SDL_mixer calls the game makes, from a shared replacement in `ports/common` and a backend for the system. [`ports/README.md`](ports/README.md) describes how the ports are put together, the changes made to the game code, and the scripted testing they share.

## Music

The game's music isn't included: it's 13 tracker modules by various composers whose licences don't allow redistribution. Without them, the game plays with its sound effects only. To build with music, put the original files in `dat/m`; [`dat/m/README.md`](dat/m/README.md) lists their names, composers and checksums. Builds made that way include the music, so don't share them. The DSi build is the exception: it leaves the music out and plays the files from the SD card, unless it's built with `MUSIC=rom`.

## Building

| System | Needs | Command |
|---|---|---|
| MS-DOS | a [DJGPP](https://github.com/andrewwutw/build-djgpp) cross-compiler | `make -f Makefile.dos` |
| Dreamcast | Docker | `ports/dreamcast/build.sh` |
| Classic Mac OS | Docker | `ports/macos/build.sh` |
| GameCube | Docker | `ports/gamecube/build.sh` |
| Wii | Docker | `ports/wii/build.sh` |
| PlayStation 2 | Docker | `ports/ps2/build.sh` |
| Nintendo 64 | Docker | `ports/n64/build.sh` |
| DSi | Docker | `ports/nds/build.sh` |
| The original SDL 1.2 version | SDL 1.2, SDL_image, SDL_mixer, zlib | `make` |

The Docker builds use [kazade/dreamcast-sdk](https://hub.docker.com/r/kazade/dreamcast-sdk), [Retro68](https://github.com/autc04/Retro68), [devkitpro/devkitppc](https://hub.docker.com/r/devkitpro/devkitppc), [ps2dev/ps2dev](https://hub.docker.com/r/ps2dev/ps2dev), libdragon's [toolchain image](https://github.com/anacierdem/libdragon-docker) and [devkitpro/devkitarm](https://hub.docker.com/r/devkitpro/devkitarm). Each port's README covers running and testing it.

## Sources

The code started from [bart9h/meritous](https://github.com/bart9h/meritous), Meritous 1.2 with a few build fixes. The maintained version of the game is at [gitlab.com/meritous/meritous](https://gitlab.com/meritous/meritous) (version 1.5); two of its fixes are included here (a buffer overflow in the first boss fight, and carriage returns in the help file), along with fixes of our own for memory leaks, a reused cache, and a map that read outside its room list. See [`ports/README.md`](ports/README.md).

`readme.txt` is the original game's readme.

## Licence

Meritous is free software under the GNU General Public License, version 3 or later ([`gpl.txt`](gpl.txt)). The ports are under the same licence. Third-party code in `ports/common/third_party` and `ports/dos/third_party` keeps its own licence: libxmp-lite (MIT), stb_image (public domain), zlib (zlib licence) and CWSDPMI (redistributable unmodified, with its documentation).
