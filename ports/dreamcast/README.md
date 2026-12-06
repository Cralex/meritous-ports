# Meritous for the Sega Dreamcast

This directory holds the Dreamcast port of Meritous. It runs directly on the hardware with [KallistiOS](https://github.com/KallistiOS/KallistiOS), the free Dreamcast SDK, and doesn't use the console's Windows CE layer. The build produces a self-booting disc image (`.cdi`) for emulators, CD-Rs and optical drive emulators.

**Status:** playable, with saved games on a VMU.

## Building

The easy way is Docker. `build.sh` runs the build in the [`kazade/dreamcast-sdk`](https://hub.docker.com/r/kazade/dreamcast-sdk) image, which has KallistiOS, GCC 15 for the SH-4 and `mkdcdisc`:

```sh
ports/dreamcast/build.sh           # build-dc/meritous.cdi
ports/dreamcast/build.sh clean
```

The image is x86-64 only; on Apple Silicon Docker runs it under emulation, which is slower but works.

With KallistiOS installed locally, source its `environ.sh` and run `make -f Makefile.dreamcast`. `mkdcdisc` must be on the `PATH` (it's in `kos/utils/mkdcdisc`).

## Running

- **Emulators:** open `meritous.cdi` in Flycast or Redream. (Flycast 2.7 on macOS 27 crashes when a disc is given on the command line; open it from the menu instead, or use a newer development build. See [flycast#2611](https://github.com/flyinghead/flycast/issues/2611).)
- **Real hardware:** burn the `.cdi` to a CD-R (DiscJuggler or ImgBurn), or copy it to a GDEMU or other optical drive emulator. The disc boots on consoles that read MIL-CDs, which is all but the last production runs. Saving needs a VMU, preferably one for Meritous alone (see [saving](#saving)).

Leaving the game (A+B+X+Y+Start) returns to the Dreamcast's menu. Flycast's built-in BIOS replacement has no menu, so without a real BIOS it boots the disc again.

The game runs at 640×480 on a VGA box. Composite and RGB (SCART) cables should get 480i, but only VGA has been tested.

## Controls

| Controller | Keyboard | Action |
|---|---|---|
| D-pad or analog stick | Arrow keys, W A S D | Move, menus |
| A or right trigger | Space | Charge the PSI circuit (hold), select |
| B | Enter | Activate, read, confirm |
| X | Tab | Map |
| Y | H | Help |
| Start | Esc | Choose on the title screen; in the game, the quit prompt (B then returns to the title); close the map or help |
| Left trigger | P | Pause |
| A+B+X+Y+Start | | Return to the Dreamcast menu |

A Dreamcast keyboard works like a PC keyboard. With neither a controller nor a keyboard plugged in, the game pauses and asks for a controller; once one is back, the left trigger resumes.

The game's prompts and its help file name the controller's buttons ("Press B to record your progress"). The help file on the disc is `ports/dreamcast/helpfile.txt`, a copy of `dat/d/helpfile.txt` with the controls rewritten; the build puts it in place of the original.

## Saving

Games are saved on a VMU, as `MERITOUS.SAV` with the game's icon; the Dreamcast's memory card manager can copy and delete it. The game uses the VMU that already holds its save, or else the first one with room (removing the old save from the other VMU), and shows a message if there's no VMU or not enough free blocks. While no VMU is attached, the title screen says the game can't be saved; when one is plugged in, the line goes, and Continue appears if it holds a save. The room check counts the old save's blocks as free, and runs before anything is written, so a save that doesn't fit leaves the previous one intact.

A save grows as the game goes on, mostly with the monsters killed and the survivors that have moved. Measured with the encoder on a real dungeon (10,459 monsters), with simulated progress:

| Progress | Blocks |
|---|---|
| A new game | 2 |
| 10% of rooms explored | 6 |
| Half the rooms, most monsters in them killed | 32 |
| Every room, 80% of monsters killed | 38 |
| Every room, only 30% killed, every survivor moved, 500 crystals left lying | 110 |

**On real hardware, use a VMU of its own for Meritous**, or one with at least 110 free blocks. The VMU writes the new save over the blocks of the old one, so removing the VMU or switching off while the game is saving can lose the save, and a VMU shared with other games may run out of room late in a long game. (If it does, the game says so and keeps the previous save; free some blocks in the Dreamcast's memory manager and save again.)

A normal Meritous save is about 600 KB, almost all of it the dungeon exactly as it was generated. The Dreamcast build is compiled with `MERITOUS_COMPACT_SAVE` (`src/savedelta.c`):

- A new dungeon is generated from a seed. Right after generation, the game serializes it with its own save functions into a 2 MB baseline kept in RAM.
- A save serializes the current state the same way and stores only the seed and how the state differs from the baseline (runs copied from it, plus the bytes in between), compressed with zlib.
- Continue regenerates the dungeon from the seed, rebuilds the baseline, and gives the reconstructed save to the game's unchanged load code. This takes about as long as starting a new game.
- The regenerated dungeon must match the original exactly (the save holds its CRC-32), so a change to the generator would make older saves unloadable. When the checkpoint tiles were fixed (see [the ports README](../README.md)), the save format went from version 1 to 2: a version 1 save's dungeon is regenerated with the original checkpoint tiles, and the game keeps saving it as version 1, so every save loads in one pass.
- The game's load code builds its lists (room connections, enemies, gems) back to front, so after a load they are put back in the saved order; otherwise the next save would no longer line up with the baseline and would be dozens of times larger.

The disc's serial is fixed (`MERITOUS`; see `Makefile.dreamcast`). Flycast keeps a virtual VMU for each serial, and mkdcdisc's default serial changed with every build, which started each build with an empty VMU.

Because a save depends on the dungeon generator, saves only load in builds whose generator (and C library `rand()`) are the same. A save from a build that generates differently is detected by its checksum and refused.

## How the port works

The game uses the SDL replacement shared by all ports (`ports/common/shim/`, see [ports/README.md](../README.md)), with this backend:

| File | What it does |
|---|---|
| `dc_video.c` | 640×480 RGB565 framebuffers. Each frame, the game's 8-bit screen is converted through a 256-colour lookup table into a hidden framebuffer, written through the SH-4 store queues, and shown from the next vertical blank. A palette change only rebuilds the table. |
| `dc_audio.c` | A KallistiOS sound stream (16-bit stereo, 22050 Hz) on the AICA, filled by the common mixer from a thread of its own. Music keeps playing while the game is busy, for example generating the dungeon. |
| `dc_sys.c` | Start-up, timing, controller and keyboard input, file paths, test hooks. |
| `dc_save.c` | Stores saved games on a VMU, with the standard file header and icon. |
| `dc_compat.h` | Included ahead of each game source. Data is read from the disc; any other file the game writes goes to the RAM disk. |

Some details:

- **Stack.** KallistiOS gives its first thread 64 KB, and the game has local arrays of up to 80 KB (it once kept a 1.2 MB array on the stack in `main()`, now on the heap). The game's `main()` is compiled as `meritous_main()` and run in a thread with a 4 MB stack.
- **C standard.** The game is compiled as `gnu17`: it declares functions as `f()` and calls them with arguments, which C23, GCC 15's default, rejects.
- **Frame pacing.** At 60 Hz each frame stays up for exactly two refreshes: a flip waits for the second vertical blank after the previous one. `SDL_Delay` sleeps through the bulk of a wait and yields for the last 12 ms, because `thd_sleep` wakes on a scheduler tick and could miss the blank.
- **Speed.** In Flycast, the game runs at a steady 30 fps. Converting a frame takes about 6 ms of the 33 ms, and mixing about 1 ms. Blitting the map's 32×32 tiles uses `memcpy` rather than `memmove`, since newlib's SH-4 `memmove` is far slower for short, misaligned rows. In play, the heap holds about 11 MB of the 16 MB, including the 4 MB game stack and the 2 MB save baseline, and about 4 MB has never been touched.
- **Display in emulators.** Flycast shows a framebuffer drawn by the CPU only after it sees a write to the one on display, and every frame here is drawn into a hidden one. After each flip, one word of the old and the new front buffer is rewritten with its own value, which real hardware ignores.
- **Disc.** `mkdcdisc` builds a MIL-CD image with the game as `1ST_READ.BIN` and `dat/` beside it. The boot header declares VGA support. The data track isn't padded, which keeps the image at about 6 MB.

## Testing

`make -f Makefile.dreamcast test-disc TEST_SCRIPT=<file>` (or `build.sh test-disc TEST_SCRIPT=<file>`) builds `build-dc/meritous-test.cdi` with the script on the disc as `TEST.TXT`, which the game then runs (see [scripted testing](../README.md#scripted-testing)). A test disc has the serial `MERITTEST`, so in Flycast it gets a VMU of its own and never touches the saves made with the game disc. Reports go to the serial port, which Flycast prints when started with `-config config:Debug.SerialConsoleEnabled=yes`.

A test disc speeds the serial port up to 1.5 Mbit/s and sends screenshots (`s`) through it as zlib-compressed hex lines. `shots.py` turns them back into BMP files:

```sh
Flycast -config config:Debug.SerialConsoleEnabled=yes -config config:Dreamcast.Cable=0 \
        build-dc/meritous-test.cdi > run.log
ports/dreamcast/shots.py run.log shots/
```

Saves and loads also log a line each: the seed, the size, how much of the save had to be stored as literal bytes, and whether a load read back exactly.

`v` compares the framebuffer on display with the frame converted through the current palette. The Dreamcast backend also has:

| Line | Action |
|---|---|
| `<ms> p` | Log the share of time since the last `p` spent converting frames, waiting for the display and mixing sound |
| `<ms> m` | Log memory use |
| `<ms> z <seed>` | Make the next new game use this dungeon seed, so runs can be repeated |
| `<ms> k` / `<ms> K` | Start / stop a sampling profiler (timer 1 at 2 kHz); `K` logs the sampled addresses as `prof <pc> <count>`, for `sh-elf-addr2line -f -e build-dc/meritous.elf` |

## Tested

To get a log from Flycast (for example after a crash), start it from a terminal with the serial console on; KallistiOS reports crashes there:

```sh
Flycast -config config:Debug.SerialConsoleEnabled=yes meritous.cdi > meritous.log
```

Tested in a Flycast development build (master of 9 November 2026) on macOS, with a VGA cable: the logo, title screen, new game, dungeon generation, movement, the PSI circuit charge and release, the map, the help file, saving to the VMU, quitting to the title, and continuing the saved game (three saves and two loads in one session, with the memory in use the same after each game) all work. The framebuffer matches the frame exactly, and the display runs at 59.65 Hz with almost every frame shown for two refreshes. The mixer runs and feeds the sound stream, but the sound hasn't yet been checked by ear.

It has not been tested on real hardware.
