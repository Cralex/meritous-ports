# Meritous for the PlayStation 2

This directory holds the PS2 port of Meritous, built with ps2sdk and gsKit. The whole game, data included, is one program, `meritous.elf`.

**Status:** experimental. In PCSX2 it plays, with sound, saving to a memory card, and Continue. Not yet tried on a real PS2.

## Building

`build.sh` runs the build in the ps2dev Docker image ([`ps2dev/ps2dev`](https://hub.docker.com/r/ps2dev/ps2dev)), adding Python and make, which the image lacks, on each run:

```sh
ports/ps2/build.sh           # build-ps2/meritous.elf
ports/ps2/build.sh clean
```

With ps2dev installed (`PS2SDK` and `GSKIT` set), `make -f Makefile.ps2` works directly.

## Running

- **PCSX2:** with a BIOS set up, choose System > Start File and pick `meritous.elf`. Turn on VSync (Settings > Graphics > Display) if the picture tears.
- **A PS2:** start `meritous.elf` from a launcher such as wLaunchELF, from a USB drive or memory card. The data is inside the ELF.

Saves go on the memory card in slot 1, which must be formatted (in the PS2's browser); the game says so if it isn't, or if there's no card: under the title screen's menu (checked once a second) and when asked to save. A card put in while the title screen is up is used straight away, and Continue appears if it holds a save.

## Controls

| DualShock | Action |
|---|---|
| Left stick or D-pad | Move |
| Cross, R1 or R2 | Charge the PSI circuit (hold, then let go); select on the title screen |
| Circle | Activate: use a trigger tile, read, confirm |
| Square or Select | Map |
| Triangle | Help |
| Start | Quit to the title screen; close the map or the help |
| L1 or L2 | Pause |

Either controller port works. With none plugged in, the game pauses and asks for one; once one is back, L1 resumes. The layout follows the other console ports (the Dreamcast's A is the PS2's Cross, its B the Circle), and the prompts and the help file (`helpfile.txt`) name the DualShock's buttons (`MERITOUS_PORT_KEYNAMES`; `port_key_text` in `ps2_sys.c`).

## Saving

With 8 MB on a memory card, the PS2 uses the game's normal saves (about 600 KB) rather than the compact ones made for small cards: `mc0:/MERITOUS/SaveFile.sav`. A save is written as `SAVE.NEW` and renamed when it's complete, so an interrupted save leaves the previous one.

The folder also holds what the PS2's browser shows for it: `icon.sys` (the title "Meritous / Saved game", the background colours and the lighting) and `meritous.ico`, a 3D icon that is a flat card showing the game's "mt" icon (`dat/i/icon.png`, scaled to the 128x128 texture). The game writes them with the first save if they're missing; without them the browser lists the folder as corrupted data. The icon format follows [mymcplus](https://github.com/thestr4ng3r/mymcplus)'s reader and renderer, which match the BIOS: Y and Z are negated, the camera looks at (0, 2.5, 0), and a frame's key count is stored as one more than the number of keys.

## How the port works

| File | What it does |
|---|---|
| `shim/ps2_sys.c` | Start-up (I/O processor reset, drivers), the built-in data, files and saves, timing, controllers, the prompts' button names, test hooks. |
| `shim/ps2_video.c` | The screen through gsKit: each frame is an 8-bit texture with the palette as its CLUT, drawn as one sprite. |
| `shim/ps2_audio.c` | Sound through audsrv, mixed in a thread of its own. |
| `shim/ps2_compat.h` | Included ahead of the game's and the common shim's sources: sends `fopen()` and `gzopen()` to the built-in data or the memory card. |
| `helpfile.txt` | The help file, naming the DualShock's buttons. |

Notes:

- **Start-up.** The I/O processor is reset and patched (`sbv_patch_enable_lmb`) so that it can load the drivers built into the program, then only the drivers the game needs are started: fileXio, the memory cards (with the serial driver they share with the controllers), the controllers and audsrv. The all-in-one `init_ps2_filesystem_driver()` hung waiting for other devices.
- **Stack.** The build gives the main thread 4 MB (`-Wl,--defsym,_stack_size=...`), made for a 1.2 MB array the game once kept on the stack in `main()` (now on the heap).
- **Data.** The archive made by `ports/gamecube/mkpak.py` (its numbers big-endian) is included by the assembler (`.incbin`), and `fopen()` reads it with `fmemopen()`.
- **Screen.** The Graphics Synthesizer takes the game's 256-colour frames directly: an 8-bit texture (PSMT8) and a 256-entry CLUT, whose entries are stored with 8-15 and 16-23 of every 32 swapped. The display is the console's standard interlaced one, 640x448 on NTSC or 640x512 on PAL. The game's status lines run to the top and bottom edges of its 640x480 picture, which a TV (and PCSX2) crops, so the picture is shrunk to 14/15 of its size, 597x448, centred, and filtered so that no rows are dropped (which also steadies thin lines on an interlaced TV); text is slightly softer. Each frame is shown for exactly two refreshes, counted by a vsync handler, as on the GameCube.
- **Sound.** 16-bit stereo at 22050 Hz through audsrv, which runs on the I/O processor. A thread above the game's priority mixes 46 ms at a time and waits for room, so the music plays on while the game is busy. Mixing the music takes a share of the 294 MHz EE: with it playing, some frames take 35 to 39 ms instead of 33.
- **Memory card.** `stat()` through fileXio says a missing folder exists, so the save folder is made every time; and fileXio can't rename files on a card, so the save is renamed with libmc's `mcRename`.

## Testing

`test/run.sh` runs a test script in [PCSX2](https://pcsx2.net), with a data folder of its own (`build-ps2/pcsx2-data`, kept apart from your PCSX2 settings and memory cards), and needs a BIOS dumped from a PS2:

```sh
PS2_BIOS=/path/to/bios.bin ports/ps2/test/run.sh script.txt
```

It builds `build-ps2/meritous-test.elf` with the script packed in as `TEST.TXT` (see [scripted testing](../README.md#scripted-testing)). A test build sends its log to the EE's serial port, which PCSX2 logs, including screenshots as hex lines, as on the Dreamcast; `run.sh` puts the log (`MERITOUS.LOG`, mixed with PCSX2's own messages) and the screenshots in `build-ps2/test-out`. PCSX2 makes a blank memory card for the test folder, which a test build formats; the game never formats a player's card. The PS2 takes longer to start than the other consoles: the title screen appears after about 11 seconds.

Commands for the PS2:

| Line | Action |
|---|---|
| `<ms> a` | Log how often the sound ran dry, and the loudest sample since the last `a` |
| `<ms> m` | Log the memory in use |

## Tested

In PCSX2 2.8.2 on macOS with a US SCPH-77001 BIOS, by script: the title screen, a new game, saving to the memory card, and Continue (offered on the title screen, and loads); by hand, the save's title and icon in the BIOS's memory card browser. Every frame is shown for two refreshes (33 to 34 ms apart) without music; the music plays, with a few longer frames. Not yet tested: a real PS2, the controllers themselves (the scripts press keys), and PAL.
