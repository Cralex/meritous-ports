# Meritous for the GameCube

This directory holds the Nintendo GameCube port of Meritous, built with devkitPro's devkitPPC and libogc. The whole game, data included, is one program, `meritous.dol`.

**Status:** playable in Dolphin, with sound, saving to a memory card, and Continue. Not yet tried on a real GameCube.

## Building

`build.sh` runs the build in devkitPro's Docker image ([`devkitpro/devkitppc`](https://hub.docker.com/r/devkitpro/devkitppc)):

```sh
ports/gamecube/build.sh           # build-gc/meritous.dol
ports/gamecube/build.sh clean
```

With devkitPro's `gamecube-dev` installed (and `DEVKITPRO` set), `make -f Makefile.gamecube` works directly.

## Running

- **Dolphin:** open `build-gc/meritous.dol` (File > Open), or run `ports/gamecube/test/run.sh`.
- **A GameCube:** load `meritous.dol` with a homebrew loader such as [Swiss](https://github.com/emukidid/swiss-gc), from an SD card adapter. The data is inside the `.dol`, so nothing else needs copying.

The game uses about 8.5 MB of the GameCube's 24 MB in play, leaving 7.5 MB free; the program itself, with its data, takes 3.9 MB.

## Controls

| Controller | Action |
|---|---|
| Control stick or D-pad | Move |
| A or R | Charge the PSI circuit (hold, then let go); select on the title screen |
| B | Activate: use a trigger tile, read, confirm |
| X or Z | Map |
| Y | Help |
| Start | Quit to the title screen; close the map or the help |
| L | Pause |

Any of the four controller ports works. The buttons follow the Dreamcast port's layout, so the game's prompts (`src/keynames.h`, built with `MERITOUS_DREAMCAST_BUTTONS`) and the help file (`helpfile.txt`, made from the Dreamcast one) name the right buttons. As on the Dreamcast, Start on the title screen selects the option rather than quitting, since there's nothing to quit to.

## Saving

Saves go to a memory card in slot A or B, as "Meritous save A" or "Meritous save B", with the game's icon, a banner made from the title logo, and the description "Meritous / Saved game", so the GameCube's memory card screen (and Dolphin's) can show, copy and delete them.

The build uses the compact save format made for the Dreamcast's VMU (`MERITOUS_COMPACT_SAVE`, `src/savedelta.c`; see [the Dreamcast README](../dreamcast/README.md#saving)): the dungeon is regenerated from its seed, and a save stores only how the game differs from it. A normal Meritous save would take 73 blocks, more than a whole 59-block card. A file needs one 8 KB block for the banner, icon and description, and the rest for the save:

| Progress (as measured on the Dreamcast) | Save data | Blocks |
|---|---|---|
| A new game | 1 KB | 2 |
| Half the rooms, most monsters in them killed | 16 KB | 4 |
| Every room, 80% of monsters killed | 19 KB | 4 |
| Every room, only 30% killed, every survivor moved, 500 crystals left lying | 56 KB | 8 |

A memory card file can't change size once made, so every save is written as a new file, under the other of the two names, and the previous save is deleted only once the new one is complete. A save can therefore grow, and a save interrupted by switching off or pulling the card leaves the previous one. The card needs room for the new save alongside the old one; if there isn't, the game says so and keeps the old one. Continue loads whichever of the two files is newer (each holds a sequence number and a CRC-32 of its contents).

A save goes to the card that holds the previous one, else the first card with room; if a save ends up on the other card, the one left behind is deleted, since Continue would find it first.

## How the port works

| File | What it does |
|---|---|
| `shim/gc_sys.c` | Start-up, the game's data, timing, controllers, test hooks. The game's `main()` runs in a thread with a 4 MB stack, since it keeps a 1.2 MB array on the stack. |
| `shim/gc_video.c` | Converts each frame to the YUV 4:2:2 framebuffer the video interface shows, and swaps between two framebuffers at the vertical blank. |
| `shim/gc_audio.c` | 16-bit stereo at 32 kHz through the audio interface's DMA, mixed in a thread of its own. |
| `shim/gc_save.c` | Saved games on a memory card. |
| `shim/gc_compat.h` | Included ahead of the game's and the common shim's sources: sends `fopen()` to the built-in data. |
| `mkpak.py` | Packs `dat/` (with this port's help file) into one archive, which `bin2s` turns into data linked into the program. |
| `helpfile.txt` | The help file, naming the controller's buttons. |

Notes:

- **Data.** A GameCube program has no file system to read from (Swiss can load a `.dol` but doesn't give it the SD card), so the 3.2 MB of data is linked in. `fopen()` finds a file in the archive by name and opens it with `fmemopen()`; there is nowhere to write files, and the game doesn't need to.
- **Screen.** The video interface shows YUV, two pixels to a 32-bit word sharing their colour (Y1 U Y2 V). Tables built from the palette give each colour's brightness and colour difference; a pair of pixels becomes one word with three table lookups and an average. Converting a frame takes a few milliseconds of the 486 MHz CPU. A new frame is shown from the next vertical blank, so the picture doesn't tear. Palette changes only rebuild the tables, since the game draws a frame after every palette change. On a PAL console (574 lines) the 480-line picture is centred.
- **Sound.** The audio interface plays one buffer at a time by DMA, and interrupts as a buffer starts. The interrupt queues the next of four 32 ms buffers and wakes the mixing thread, which runs above the game's priority and refills the finished ones from the shared mixer, so the music plays on while the game builds a dungeon. If the mixer ever falls behind, a buffer of silence is played instead. Samples go to the audio interface right channel first, as Dolphin plays them.
- **Memory card writes.** A single `CARD_Write()` of several 8 KB sectors wrote only the first in Dolphin, so files are written a sector at a time.
- **`char`.** GCC makes `char` unsigned on PowerPC; the build uses `-fsigned-char`, as the game expects.

## Testing

`test/run.sh` runs the game in [Dolphin](https://dolphin-emu.org) (by default `/Applications/Dolphin.app`; set `DOLPHIN` for another):

```sh
ports/gamecube/test/run.sh             # play build-gc/meritous.dol in Dolphin
ports/gamecube/test/run.sh script.txt  # run a test script
```

With a script, `run.sh` builds `build-gc/meritous-test.dol` with the script packed in as `TEST.TXT` (see [scripted testing](../README.md#scripted-testing)) and runs it with a Dolphin user folder of its own, `build-gc/dolphin-user`, so tests never touch your Dolphin settings or memory cards. The test build sends its log to Dolphin's OSReport output (`SYS_STDIO_Report`), including screenshots as hex lines, as on the Dreamcast. When the script ends, `run.sh` stops Dolphin and puts the log (`MERITOUS.LOG`), the screenshots and the sound the game played (`sound.wav`, from Dolphin's audio dump) in `build-gc/test-out`. The test memory cards (GCI folders in `build-gc/dolphin-user/GC`) are kept between runs, so one run can save and the next continue.

Dolphin shows its window during a test: run without one (`-v Null`), macOS throttled it as a background app (App Nap) and the game ran some 30 times too slowly.

Commands for the GameCube:

| Line | Action |
|---|---|
| `<ms> a` | Log how often the sound ran dry, and the loudest sample since the last `a` |
| `<ms> m` | Log the memory in use and free |
| `<ms> z <seed>` | The next new game uses this seed |

## Tested

In Dolphin 2609 on macOS: the title screen, a new game, saving (to a card in slot A, as a 2-block file), saving again (the file changes name and the old one is deleted), and Continue (the dungeon regenerates and the save reads back exactly). The game runs at 30 fps, and the sound recorded by Dolphin never ran dry, through dungeon generation and loading. The banner, icon and description decoded from the card file look right. Not yet tested: a real GameCube, a PAL or progressive-scan display, a save that outgrows its file, a full card, and slot B.
