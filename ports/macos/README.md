# Meritous for classic Mac OS

This directory holds the classic Mac OS port of Meritous: a native PowerPC application for Mac OS 7.6 to 9.2 (and probably System 7.5), built with [Retro68](https://github.com/autc04/Retro68).

**Status:** playable in QEMU (a G4 Mac running Mac OS 9.2.1) and on [Infinite Mac](https://infinitemac.org/) with Mac OS 7.6 and 8.5, with saving, Continue and sound. Not yet tried on a real Mac.

## Building

`build.sh` runs the build in Retro68's Docker image ([`ghcr.io/autc04/retro68`](https://github.com/autc04/Retro68/pkgs/container/retro68)), which has GCC for PowerPC Mac OS, Apple's Rez and hfsutils:

```sh
ports/macos/build.sh           # build-mac/Meritous.dsk
ports/macos/build.sh app       # only build-mac/Meritous.bin
ports/macos/build.sh clean
```

The image is x86-64 only; on Apple Silicon Docker runs it under emulation. With Retro68 installed locally, run `make -f Makefile.macos RETRO68=<toolchain directory>`.

The build makes:

- `build-mac/Meritous.bin`: the application, in MacBinary so its resources survive outside a Mac.
- `build-mac/Meritous.dsk`: an HFS disk image holding a **Meritous** folder with the application and its `dat` folder, ready to copy to a Mac or mount in an emulator.

## Running

Copy the Meritous folder (the application and `dat` together) to the Mac's disk and open **Meritous**. It needs a PowerPC Mac and about 32 MB of free memory (20 MB at the least); a G3 or faster is recommended. On a 68k Mac it says that it needs a PowerPC and quits.

Mac OS 7.6, 8.5 and 9.2.1 have been tried. The application uses only InterfaceLib and calls that date from System 7, so System 7.5 should work too; older systems lack Sound Manager 3.0, which the sound needs. Mac OS X's Classic environment hasn't been tried.

The game switches the main screen to 256 colours, hides the menu bar and draws in the middle of the screen, then puts everything back when it quits. Screens that can't show 256 colours are used at thousands or millions of colours instead. **Command-Q** asks to quit, like Escape.

Saved games go in the Meritous folder, as `SaveFile.sav` (about 600 KB). If that folder can't be written to (on a CD, a locked disk or a read-only shared volume), the game warns before it starts: it can still be played, but saving won't work. Copy the Meritous folder to a disk you can write to first.

## Controls

As in the original: arrow keys (or the keypad's 8/4/6/2) to move, Space to charge the PSI circuit, Return or Enter to activate, Tab for the map, H for help, P to pause, Escape for the quit prompt.

## How the port works

The game code in `src/` is unchanged; `ports/common/shim` provides SDL 1.2, and this backend provides the Mac side:

| File | What it does |
|---|---|
| `shim/mac_sys.c` | Toolbox start-up, the game's folder as the default directory, the log file (`MERITOUS.LOG`, written only when a test script is running), keyboard input with `GetKeys`, timing with `Microseconds`, test hooks, shutdown. |
| `shim/mac_video.c` | Switches the screen to 256 colours, covers it with a window, and copies each frame straight into screen memory just after the display's vertical blank, loading the game's palette into the display's colour table with `SetEntries`. At 16 or 32 bits, frames go through a lookup table. |
| `shim/mac_audio.c` | Sound Manager output: 16-bit stereo at 22050 Hz, as short buffers queued with `bufferCmd`. |
| `shim/mac_compat.h` | Included ahead of the game's and the common shim's sources: turns `dat/i/title.png` into the Mac path `:dat:i:title.png`, has `rand()` top up the sound queue, and sends `malloc()` and friends to `mac_alloc.c` (see below). |
| `shim/mac_alloc.c` | Memory allocation for the game: small blocks from 64 KB chunks with a free list per size, larger ones from `NewPtr`. |
| `meritous.r` | Resources: the code fragment (with a 3 MB stack), a 32 MB memory partition, the Finder icon and bundle, and the version. |
| `mkicon.py` | Makes the Finder icons (`ICN#`, `icl8`, and 16×16 `ics#` and `ics8`) from the game's own window icon, `dat/i/icon.png` with its mask `dat/d/iconmask.dat`, matching its colours to the Mac's standard 256. |
| `setbundle.py` | Sets the Finder's "has bundle" flag in the MacBinary header (Rez can't), without which the Finder shows a generic application icon. |
| `needppc.c` | The application's 68k code: on a 68k Mac, which ignores the PowerPC code and would otherwise fail with error -192, it shows an alert saying the game needs a PowerPC. Compiled with Retro68's 68k compiler and merged into the application. |
| `mkdisk.sh` | Makes the HFS disk image with hfsutils. |

Notes:

- **Paths.** Retro68's C library passes paths to the File Manager unchanged, so `mac_compat.h` converts the game's Unix-style relative paths. At start-up the default directory is set to the application's folder, so the data is found however the game was opened.
- **Stack.** The `cfrg` resource asks for a 3 MB stack, made for a 1.2 MB array the game once kept on the stack in `main()` (now on the heap); it still has local arrays of up to 80 KB.
- **Sound.** As on DOS, audio is mixed on the game's own thread. `port_audio_pump()` keeps up to eight 23 ms buffers (186 ms) queued on a sound channel, each followed by a `callBackCmd` whose callback only counts finished buffers, so nothing runs at interrupt time. With four buffers (93 ms) the queue often ran dry in QEMU, where the Sound Manager takes buffers in bursts. Building the dungeon and placing its monsters take a long time without drawing anything, so the game's `rand()` is wrapped to top up the queue every 1024 calls: in QEMU, the longest gap while starting a new game fell from 447 ms to 8 ms.
- **Tearing.** A VBL task on the screen's slot counts vertical blanks, and each frame is copied just after one, ahead of the beam. If no vertical blank arrives within 25 ms eight times in a row (QEMU's display driver never signals one), frames are copied straight away, and the log says so.
- **Music** is read into memory and loaded with `xmp_load_module_from_memory`: libxmp's own loader calls `stat()`, which Retro68's C library doesn't implement. (All ports now load music this way.)
- **Memory.** Retro68's `malloc()` calls `NewPtr()` for every block, and the Memory Manager slows down with the game's 10,000-odd small blocks (monsters and gems): quitting to the title spent 0.7 s freeing them in QEMU, and several seconds on a slower emulator. `mac_alloc.c` serves blocks up to 1 KB from 64 KB chunks with a free list for each size, so allocating and freeing are quick; freed blocks are kept for reuse. Quitting to the title now stalls for 13 ms in QEMU instead of 1.3 s.
- **Byte order and `char`.** PowerPC is big-endian; the game reads and writes its files a byte at a time, so its saves and data work unchanged. GCC makes `char` unsigned on PowerPC, so the build uses `-fsigned-char`, as on x86.
- **Speed.** In QEMU the game runs at a steady 30 fps (most frames 32 to 34 ms apart), and about 24 MB of the 32 MB partition stays free in play.

## Testing

`test/run.sh` installs the current build on an emulated Mac's disk and boots it in QEMU (`brew install qemu`). It needs a raw disk image with Mac OS 8.6 to 9.2 installed on a volume named **Macintosh HD**, which you make once from a Mac OS install CD:

```sh
qemu-img create -f raw os9.img 1G
qemu-system-ppc -M mac99,via=pmu -m 512 -g 1024x768x32 \
    -drive file=os9.img,format=raw,media=disk -cdrom <Mac OS 9 CD image> -boot d
```

Initialize the disk with Drive Setup (on the CD, in Utilities) as **Macintosh HD**, install Mac OS, and shut down. Then:

```sh
MAC_DISK=os9.img ports/macos/test/run.sh             # install the build and boot, to play by hand
MAC_DISK=os9.img ports/macos/test/run.sh script.txt  # run a test script
```

With a script, `run.sh` also puts **Launch Meritous** (`test/launcher.c`) in Startup Items, so the game starts as soon as the Mac does and runs the script (see [scripted testing](../README.md#scripted-testing)). The game switches the Mac off at the end, and `run.sh` copies `MERITOUS.LOG` and any screenshots to `build-mac/test-out`. `HEADLESS=1` runs without a window. The Mac's disk is mounted on the host with `hdiutil`, so `run.sh` needs a macOS host; `test/macbin.py` unpacks the MacBinary application onto it with its resource fork and Finder type.

Two more commands are available on the Mac:

| Line | Action |
|---|---|
| `<ms> a` | Log the sound buffers queued and played, how often the queue ran dry, and since the last `a`, the loudest sample and the longest time between top-ups of the queue |
| `<ms> m` | Log the free memory in the game's partition |

**Sound in QEMU.** Upstream QEMU doesn't emulate the Mac's sound chip, so the emulated Mac is silent: the Sound Manager takes the game's sound and plays it to nowhere. QEMU's `usb-audio` device doesn't help, as Mac OS 9.2.1 has no driver for it. To hear the game, use a QEMU build with the "Screamer" sound chip (see [E-Maculation](https://www.emaculation.com/forum/viewtopic.php?t=8848)).

If a run is cut short, the next start-up checks the disk and waits for its dialog to be dismissed; turning off "Warn me if computer was shut down improperly" in the General Controls control panel avoids that.

## Tested

In QEMU 11.1 (`mac99`, a G4 with 512 MB) with Mac OS 9.2.1 on macOS: the logo, title screen, new game, dungeon generation, movement, saving, and Continue (the loaded game matches the saved one) all work. The Sound Manager consumes the mixed sound at the playback rate, with the queue running dry only during the silent start-up (QEMU has no Mac sound chip, so it can't be heard there). The picture on screen matches the frame exactly. On Infinite Mac, the game played with good sound on Mac OS 7.6 and 8.5 (PowerPC), and quits to the title promptly since the allocator change, and on a 68k Quadra with System 7.5 the 68k stub shows its alert (before the stub, that failed with error -192). Not yet tested: a real Mac, screens that stay at thousands or millions of colours, System 7.5 on a PowerPC, the vertical-blank sync on a display that signals it, and the Classic environment.
