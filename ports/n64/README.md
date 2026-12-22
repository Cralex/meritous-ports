# Meritous for the Nintendo 64

This directory holds the N64 port of Meritous, built with [libdragon](https://github.com/DragonMinded/libdragon). The game and its data are one ROM, built twice for two kinds of cartridge save memory: `meritous.z64` saves in 128 KB of SRAM, and `meritous-flash.z64` in 128 KB of FlashRAM. A third ROM, `meritous-compat.z64`, is for emulators that can't run libdragon's code for the RSP (see [Other emulators](#other-emulators)). They all need the Expansion Pak.

**Status:** experimental. In ares it plays at the game's full speed (30 frames a second) with sound, and saves and continues. `meritous-compat.z64` plays and saves in RetroArch's Mupen64Plus-Next, with GLideN64, its usual renderer, as well as with angrylion, and in ParaLLEl-N64. It hasn't been tried on a real N64 or a flash cartridge.

## Building

`build.sh` runs the build in a Docker image made from `Dockerfile` the first time:

```sh
ports/n64/build.sh           # build-n64/meritous.z64, meritous-flash.z64 and meritous-compat.z64
ports/n64/build.sh clean
```

The image is libdragon's toolchain image ([`ghcr.io/anacierdem/libdragon`](https://github.com/anacierdem/libdragon-docker), pinned by digest), with libdragon built from a pinned commit of its trunk. The toolchain is built for x86-64 only, so on an ARM Mac Docker runs it under Rosetta. With libdragon installed (`N64_INST` set), `make -f Makefile.n64` works directly.

## Running

- **ares:** `ports/n64/test/run.sh` opens the ROM in [ares](https://ares-emu.net) with the Expansion Pak, without changing your ares settings. Or choose Load > Nintendo 64 in ares, with the Expansion Pak turned on in its settings.
- **An N64:** with the Expansion Pak in, run `meritous.z64` or `meritous-flash.z64` from a flash cartridge, such as the SummerCart64 or an EverDrive 64. The ROM's header asks for its save memory (see [Saving](#saving)). Use `meritous-flash.z64` on a cartridge or emulator that provides only the save types of retail games.
- **Other emulators:** see below.

Without the Expansion Pak, the game says it needs one and stops. The ROMs' headers mark them region-free, so emulators and flash cartridges run them on an NTSC or a PAL console; libdragon finds out which as it starts.

### Other emulators

`meritous.z64` and `meritous-flash.z64` need an emulator that runs the N64's graphics and sound processor (the RSP) as it is, like any libdragon program: libdragon sends the drawing to the graphics chip (the RDP) through its own code for the RSP, which the shortcuts most emulators take for retail games ("high-level emulation", HLE) don't recognise. In RetroArch's Mupen64Plus-Next and ParaLLEl-N64, which web players use, they crash or show a black screen with the usual settings.

`meritous-compat.z64` never uses the RSP: the CPU writes the RDP's commands itself and starts it on them. At start-up the game checks whether what the RDP draws reaches the N64's memory:

- **It does** in emulators that draw as the RDP does, such as angrylion. The RDP draws the map and puts each frame on the screen, as in the other ROMs.
- **It doesn't** in emulators that draw with the computer's graphics chip and copy back only the picture on the screen. The RDP still puts each frame on the screen, but the CPU draws the map (see `cpu_map` in `n64_video.c`).

It saves in 32 KB of SRAM, which these emulators give a ROM whose header asks for SRAM (see [Saving](#saving)).

Tried in RetroArch 1.22.2 on macOS, with the cores' nightly builds, except GLideN64 (see below):

| Core, renderer | `meritous.z64` | `meritous-compat.z64` |
|---|---|---|
| ParaLLEl-N64, automatic (an HLE renderer here) | black screen | plays, about 28 frames a second; the CPU draws the map; text a little blurred, as the renderer blends the frame's two fields |
| ParaLLEl-N64, angrylion, with the cxd4 RSP | plays, about 24 frames a second | plays; the RDP draws the map |
| Mupen64Plus-Next, GLideN64 (its usual setting) | the core crashes (in its HLE RSP) | plays, with frame-buffer emulation on or off; the CPU draws the map |
| Mupen64Plus-Next, angrylion (HLE RSP) | the core crashes with the HLE RSP; libdragon's RSP stalls with cxd4 or ParaLLEl-RSP | plays, about 27 frames a second; the RDP draws the map |

GLideN64 shows nothing, not even the SDK's own demos, in the macOS nightly of Mupen64Plus-Next on an ARM Mac, so it was tried in RetroArch 1.18 on Linux (x86-64 under Rosetta, in Docker, with Mesa's software OpenGL), with the core's nightly build and its interpreter (its recompiler crashes there under Rosetta).

These emulators run a ROM they don't know with the CPU at about a third of the N64's speed, counting every instruction alike (cache and memory cost nothing extra). The game itself fits in that; drawing on the CPU doesn't, which is why the compat build gets the RDP to draw, and draws the map with as few instructions as it can where it must.

## Controls

| N64 controller | Action |
|---|---|
| Stick or D-pad | Move |
| A or Z | Charge the PSI circuit (hold, then let go); select on the title screen |
| B | Activate: use a trigger tile, read, confirm |
| R | Map |
| C-Up | Help |
| Start | Quit to the title screen; close the map or the help |
| L | Pause |

Any controller port works. With no controller plugged in, the game pauses and asks for one. The layout follows the other console ports. The prompts and the help file (`helpfile.txt`) name the N64 controller's buttons (`MERITOUS_PORT_KEYNAMES`; `port_key_text` in `n64_sys.c`).

## Memory

The N64 has 4 MB of RAM, or 8 MB with the Expansion Pak. In play, the heap holds about 6.3 MB: the dungeon's map and its 10,000 or so monsters, and 360 KB for the dungeon as it was generated, kept for saving. The program takes 930 KB and the stack 256 KB, which leaves about 640 KB never used. The game's data stays on the cartridge (libdragon's DragonFS) and is read when the game opens a file, so only what the game has loaded takes memory.

The ending needs room for its pictures, among them a 1280x960 circuit (1.2 MB). Before it starts, the game frees the monsters and the dungeon kept for saving, about 1.3 MB, but in pieces: no 1.2 MB block is free. So the circuit is kept as 960 rows in blocks of their own (`MERITOUS_ENDING_LOW_MEMORY`), decoded once before the ending starts (about 1.5 s), and each flash copies the 640x480 part it shows. The ending's pictures are freed when it ends, so a new game afterwards has the memory it had before.

Two changes to the shared game code make it fit: the title screen's ripple table moved from the stack to the heap, and monster records are smaller and allocated in blocks (see [the ports README](../README.md)).

## Saving

Games are saved in the cartridge's save memory. The ROMs' headers (the homebrew header that `ed64romconfig` writes) ask for different save memory, and the program reads its own header to know which it has:

- **`meritous.z64`: 128 KB of battery-backed SRAM** (the "SRAM 1Mbit" save type). No retail game used this much SRAM; flash cartridges and ares provide it. At start-up the game checks that all 128 KB is there: it writes to four places and reads them back, then restores them, since a cartridge with less SRAM repeats it.
- **`meritous-flash.z64`: 128 KB of FlashRAM**, the save memory of retail games such as Paper Mario. It is erased in sectors of 16 KB and written in pages of 128 bytes, through commands written to the chip. At start-up the game reads the chip's identifier. The first Macronix chips (1997 and 1998) take read addresses in 16-bit units, so for those the game halves them.

- **`meritous-compat.z64`: 32 KB of SRAM**, as retail games had. Emulators that look a game up in their list of retail games (mupen64plus and its descendants, including RetroArch's Mupen64Plus-Next and ParaLLEl-N64) give a ROM they don't know the 32 KB of SRAM if its header asks for SRAM, of either size. Mupen64Plus-Next also gives it 128 KB of FlashRAM if the header asks for that, which the libultra build ([`libultra/`](libultra/README.md)) uses. Where `meritous.z64` asks for 128 KB and finds only 32 KB, it uses that too.

Without the save memory its header asks for, the title screen says the game can't be saved, and a save point says so too.

128 KB holds two slots of 64 KB. A save goes in the slot that doesn't hold the newest one, with its header written last, so switching off while saving leaves the previous save. On FlashRAM, the slot's first sector is erased first, which takes away the old header, and the first page, with the new header, is written last. Each slot's header holds "MRTS", a sequence number, the save's length and its CRC-32. Continue loads the newest slot whose data matches its CRC. A save is checked by reading it back.

32 KB holds two slots of 16 KB. A save too big for one (late in a long game) takes the whole 32 KB from the first slot's place, so while it's being written there's no earlier save to fall back on; a save over 32 KB can't be made.

The saves are in the compact format made for the Dreamcast's VMU (`MERITOUS_COMPACT_SAVE`, `src/savedelta.c`; see [the Dreamcast README](../dreamcast/README.md#saving)): the dungeon is generated from a seed, and a save holds only how the game differs from it. A save is under 1 KB in a new game, about 19 KB late in a typical one, and about 56 KB in an extreme one, which still fits a 64 KB slot but not 32 KB of SRAM.

The other ports keep the new dungeon's serialized form (the baseline, 2.1 MB) in RAM to compare saves against. The N64 hasn't room for it, so it keeps it compressed (`MERITOUS_COMPACT_BASELINE`): in 16 KB pieces compressed separately with zlib, about 360 KB in all, which a save or a load decompresses as it goes. Only every 128th byte of it is indexed for matching (a 64 KB index instead of 512 KB). The saves are the same as the other ports'.

This costs time on the N64's CPU. The music pauses while the game saves and while it builds or loads a dungeon (`MERITOUS_PAUSE_MUSIC`), since mixing it takes about a quarter of the CPU; that made each about 15% faster. In ares:

| | Time |
|---|---|
| Keeping a new dungeon, after generating it | about 4 s (the loading bar's last quarter) |
| Saving | about 3.4 s |
| Continuing: generating the dungeon again and keeping it | about 10 s |
| Continuing: checking the save | about 1 s |
| Continuing: loading it | about 5.5 s |

## How the port works

| File | What it does |
|---|---|
| `shim/n64_sys.c` | Start-up (the Expansion Pak check), the game's data, timing, controllers, the prompts' button names, test hooks |
| `shim/n64_save.c` | Saved games in the cartridge's SRAM (128 KB or 32 KB) or FlashRAM |
| `shim/n64_video.c` | The screen: the RDP converts each frame to the display's colours and draws the map; built with `N64_CPU_DRAW` for the compat ROM, the CPU gives the RDP its commands |
| `shim/n64_audio.c` | Sound through the audio interface's DMA, mixed on the game's thread |
| `shim/n64_compat.h` | Included ahead of the game's and the common shim's sources: sends `fopen()` to the cartridge's file system, and blits' rows to `n64_copy_row` |
| `helpfile.txt` | The help file, naming the N64 controller's buttons |
| `Dockerfile`, `build.sh` | The build environment |
| `test/run.sh` | The ares test runner |

Notes:

- **Stack.** libdragon gives the program a 64 KB stack. The game keeps arrays of up to 80 KB on it (`ActivateRand` in `demon.c`, the dungeon generator's queue in `mapgen.c`), so the Dockerfile patches libdragon to give 256 KB.
- **Screen.** 640x480, interlaced, in 16-bit colour, with two framebuffers. The game draws 8-bit frames. The RDP copies each one into a framebuffer as a CI8 texture, looking each pixel up in the palette (a TLUT) as it goes.
- **The whole frame on the TV.** libdragon's standard timing shows 474 of the 480 lines. The video chip also leaves out the first 8 and last 7 pixels of a line when the picture starts inside the TV's active line. The game's status lines are at those edges. So the framebuffers are 656 pixels wide, with 8 black pixels on each side, and the picture starts 8 pixels earlier, ends 8 later and runs 480 lines (`show_whole_frame` in `n64_video.c`). The picture isn't scaled. A CRT TV still crops some of the edges, as it does on every console.
- **Drawing the map.** The VR4300's memory is slow: clearing the frame takes 19 ms, and drawing the map's tiles with the CPU took about 30 ms more. So the RDP draws the map. `DrawLevel` brackets its work with `port_hw_begin` and `port_hw_end` (with `MERITOUS_PORT_HWBLIT`). In between, the common shim passes fills and opaque blits to the screen to the backend (with `PORT_HWBLIT`; see `port.h`).
  - The RDP's copy mode writes only 16-bit images. So the frame is treated as a 16-bit image 320 pixels wide, and the tiles are copied two pixels at a time.
  - When the view's scroll is odd, the frame starts one byte into its buffer, so the tiles line up on pairs again. The CPU writes the columns at the screen's edges, which don't form whole pairs.
  - Each different tile is loaded into the RDP's texture memory once a frame and drawn wherever it appears.
  - The map now takes about 4 ms a frame, down from about 50. The `r` test command checks it against a CPU redraw.
- **Sound.** 16-bit stereo at 22050 Hz. There are no threads, so the sound is mixed on the game's thread: whenever the game draws a frame, and while it waits for the next one. A wait only mixes a buffer if one fits in the time left. Mixing the music takes about a quarter of the CPU. The buffers go to the audio interface as libdragon's audio functions would send them (six of 1/25 s; the interface's interrupt queues the next two at most), but with their physical address: libdragon gives the interface the address as the CPU sees it (0xA0xxxxxx), whose top bits the N64 ignores, and Mupen64Plus-Next crashes on it.
- **The compat ROM's drawing** (`N64_CPU_DRAW`). The commands are the ones rdpq sends for the same drawing, written by the CPU into a list in uncached memory (`rdp_run` starts the RDP on it and waits). The screen is libdragon's standard 640x480, without the wider framebuffers, which those emulators don't show. Where the CPU draws the map, it leaves out the whole-frame fill (the tiles cover the frame whatever the scroll), and copies the tiles' rows inline, 8 bytes at a time with the VR4300's unaligned stores.

## Testing

`test/run.sh` runs a test script in ares:

```sh
ports/n64/test/run.sh script.txt
```

It builds `build-n64/meritous-test.z64` with the script in its file system as `TEST.TXT` (see [scripted testing](../README.md#scripted-testing)). It runs that with the sound muted and the Expansion Pak in, and keeps running when its window isn't in front. The game's log goes to the IS-Viewer, which ares prints. `run.sh` puts the log (`MERITOUS.LOG`) and the screenshots in `build-n64/test-out`. `TIMEOUT` (seconds, default 300) stops a run that hangs. `ARES_ARGS` adds ares options; `--setting Nintendo64/ExpansionPak=false` tries the game without the Expansion Pak.

Commands for the N64:

| Line | Action |
|---|---|
| `<ms> m` | Log the memory in use (program, heap, deepest stack), the largest block free, the monsters and the gems lying around |
| `<ms> a` | Log how often the sound ran dry, and the loudest sample since the last `a` |
| `<ms> p` | Log where the time went since the last `p`: screen updates, waiting, the game, and the sound mixing within those |
| `<ms> r 1` / `<ms> r 0` | Start or stop checking each frame's map, drawn by the RDP, against a CPU redraw; `r 0` logs the result |
| `<ms> z <seed>` | The next new game's dungeon is generated from this seed |
| `<ms> w` | Save the game, as at a save point. Only in play: during loading or on the title screen it saves a missing or half-built dungeon and crashes |

`SAVETYPE=flashram` builds the test ROM to save in FlashRAM instead of SRAM, `SAVETYPE=sram256k` in 32 KB of SRAM. `COMPAT=1` (to `build.sh test-z64`) builds it from the compat build's program. ares writes the save memory to a file beside the ROM (`build-n64/meritous-test.ram`, or `.flash` for FlashRAM) only when it closes normally, not when `run.sh` stops it, so a test that saves and continues does both in one run (quit to the title screen with Escape, confirm, and choose Continue). Delete the file to start a test without a save.

## Tested

In ares v148 on macOS, by script:
- The title screen, a new game and play, with music. Frames come every 33 ms when walking.
- The map drawn by the RDP matched a CPU redraw in every frame checked, including frames with an odd scroll.
- The framebuffer on display matched the frame through the palette, with black margins.
- Without the Expansion Pak, the message.
- The normal ending (with the `e` command): the fly-over with the circuit's flashes, the story's text, the credits and the last picture; and a new game after it.
- Saving, then quitting to the title screen and continuing, on SRAM and on FlashRAM: the save (138 bytes) loads, its CRC matches, and the game reads it back exactly. Three saves in a row go to alternate slots, and Continue loads the third. Without SRAM (by changing the save type in the ROM's header), the game doesn't save.
- In 32 KB of SRAM: two saves of 7 KB (after the `b` command, which marks the dungeon explored) go to alternate slots, and Continue loads the second. With the slots made 4 KB for the test, both took the whole 32 KB, and Continue loaded the second.

In RetroArch 1.22.2 on macOS, by script (the log comes from the IS-Viewer, which the cores print): the results in [Other emulators](#other-emulators). With `meritous-compat.z64`, the map drawn by the RDP (ParaLLEl-N64 and Mupen64Plus-Next with angrylion) or by the CPU (ParaLLEl-N64's automatic renderer) matched the game's own drawing in every frame checked; with angrylion the screen matched the frame exactly; and saving, quitting and continuing worked in all four. RetroArch kept the save in its `.srm` file when it closed, and the next run continued from it. `meritous.z64` in ParaLLEl-N64 with angrylion found only 32 KB of SRAM and saved and continued in it.

In Mupen64Plus-Next with GLideN64 on Linux, by script: `meritous-compat.z64` showed the title screen, the loading screen and play as the game drew them, with frame-buffer emulation on and off; the map drawn by the CPU matched the game's own drawing in every frame checked; saving and continuing worked.

Not yet tested: a real N64 or flash cartridge, FlashRAM with ares's newer emulation (after v148, which models the chips' timing and their erasing; v148's erases only 128 bytes, and starts an erase or a write on the 0xD2 command, which the game also sends), a save kept across closing ares (it writes the SRAM file when it closes normally), large saves late in a game, the controllers themselves (the scripts press keys), and PAL.
