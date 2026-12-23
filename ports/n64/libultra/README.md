# The N64 port built with libultra

An experiment: the N64 port built with Nintendo's libultra and RSP microcode instead of libdragon, for emulators that only draw what retail games' microcode sends them. That includes GLideN64, the usual renderer of RetroArch's Mupen64Plus-Next, and web players built on it. The game, its sound and saving are the same code as in the libdragon ROMs. Only the system layer is different.

**For personal use only.** The ROM contains Nintendo's libultra, boot code and microcode, so it mustn't be shared or uploaded anywhere. This directory has only this port's own code; the SDK isn't in the repository.

## Building

It needs a clone of [n64sdkmod](https://github.com/ModernN64SDKArchives/n64sdkmod) (Modern SDK's packages: the compiler, libultra, the microcode and the boot code), by default in `~/Claude/n64-sdk/n64sdkmod` (or set `N64SDKMOD`). `build.sh` makes a Docker image from it (`Dockerfile`) and builds in it:

```sh
ports/n64/libultra/build.sh                    # build-n64u/meritous-libultra.z64
ports/n64/libultra/build.sh MUSIC=0            # build-n64u/meritous-libultra-nomusic.z64
ports/n64/libultra/build.sh test-z64 TEST_SCRIPT=path/to/script.txt
ports/n64/libultra/build.sh clean
```

The ROM includes the music from `dat/m` when it's there. Mixing it takes about a sixth of the CPU's time in play; without it (`MUSIC=0`), play holds 30 frames a second in Mupen64Plus-Next where it otherwise drops. `RATE=11025` mixes all the sound at 11 kHz instead of 22 kHz (`build-n64u/meritous-libultra-11k.z64`), which keeps the music for about two thirds of the cost, with duller sound. `SAVETYPE=sram32k` makes the ROM save in 32 KB of SRAM instead of FlashRAM.

## How it works

| Part | File | How |
|---|---|---|
| Start-up | `lu_entry.s`, `lu_sys.c` | libultra's idle thread starts the VI manager, a thread for the AI's interrupt, and the game's thread. |
| The game's data | `mkarchive.py`, `lu_sys.c` | `dat/` is an archive in the ROM after the program. newlib's `open` and `read` read it by DMA, so the game's `fopen` works as it is. |
| The screen | `lu_video.c` | The CPU draws each 8-bit frame, the map included. A display list for S2DEX2 loads the palette and copies the frame into the framebuffer as a background (`gSPBgRectCopy`). 640x480, interlaced, 16-bit. |
| Sound and saving | `n64_audio.c`, `n64_save.c` in `../shim` | Unchanged, on `lu_dragon.c`, which supplies the few libdragon functions they use: the timer, interrupts, cartridge DMA, uncached memory and the AI's interrupt. Saves go in 128 KB of FlashRAM, which Mupen64Plus-Next gives a ROM whose header asks for it, like the 128 KB of `meritous-flash.z64`. |
| The log | `lu_sys.c` | newlib's `stderr` goes to the IS-Viewer, which emulators print. |

Two libultra details: threads start with `$gp` at 0, and newlib reaches its state through `$gp`, so `lu_start_thread` sets it. libultra's raw PI functions add the ROM's base to every address, which would make the SRAM's 0x08000000 a ROM address, so `lu_dragon.c` drives the PI's registers itself.

## Tested

Mupen64Plus-Next's FlashRAM answers only a read of exactly 8 bytes for the chip's identifier, and reading it sets the status's "write busy" bit until the program clears the status, as libultra does after each operation. `n64_save.c` now does both, which should also let `meritous-flash.z64` save in that emulator (not tried; it still saves and continues in ares).

In RetroArch 1.18 on Linux, in Docker (Mesa's software OpenGL), with Mupen64Plus-Next's nightly build and its interpreter: with GLideN64 and with angrylion, the title screen. With GLideN64, by script: a new game, play, the map, saving, quitting and continuing, in 32 KB of SRAM and in FlashRAM; the framebuffer matched the game's frame exactly. With FlashRAM, a new session continued from the save RetroArch had kept. (GLideN64 in the macOS build of Mupen64Plus-Next on an ARM Mac shows nothing, not even the SDK's demos.)
