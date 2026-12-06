# Meritous for the Nintendo 64

This directory holds the N64 port of Meritous, built with [libdragon](https://github.com/DragonMinded/libdragon). The game and its data are one ROM, `meritous.z64`. It needs the Expansion Pak.

**Status:** a prototype. In ares it plays at the game's full speed (30 frames a second) with sound. It can't save yet. It hasn't been tried on a real N64.

## Building

`build.sh` runs the build in a Docker image made from `Dockerfile` the first time:

```sh
ports/n64/build.sh           # build-n64/meritous.z64
ports/n64/build.sh clean
```

The image is libdragon's toolchain image ([`ghcr.io/anacierdem/libdragon`](https://github.com/anacierdem/libdragon-docker), pinned by digest), with libdragon built from a pinned commit of its trunk. The toolchain is built for x86-64 only, so on an ARM Mac Docker runs it under Rosetta. With libdragon installed (`N64_INST` set), `make -f Makefile.n64` works directly.

## Running

- **ares:** `ports/n64/test/run.sh` opens the ROM in [ares](https://ares-emu.net) with the Expansion Pak, without changing your ares settings. Or choose Load > Nintendo 64 in ares, with the Expansion Pak turned on in its settings.
- **An N64:** with the Expansion Pak in, run `meritous.z64` from a flash cartridge.

Without the Expansion Pak, the game says it needs one and stops.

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

The N64 has 4 MB of RAM, or 8 MB with the Expansion Pak. In play, the heap holds about 5.9 MB, most of it the dungeon's map and its 10,000 or so monsters. The program takes 840 KB and the stack 256 KB, which leaves about 870 KB never used. The game's data stays on the cartridge (libdragon's DragonFS) and is read when the game opens a file, so only what the game has loaded takes memory.

Two changes to the shared game code make it fit: the title screen's ripple table moved from the stack to the heap, and monster records are smaller and allocated in blocks (see [the ports README](../README.md)).

Saving needs more: a compact save keeps a copy of the new dungeon to compare against (the baseline), which doesn't fit beside the game. Saving to a Controller Pak or the cartridge is still to do.

## How the port works

| File | What it does |
|---|---|
| `shim/n64_sys.c` | Start-up (the Expansion Pak check), the game's data, timing, controllers, the prompts' button names, test hooks |
| `shim/n64_video.c` | The screen: the RDP converts each frame to the display's colours and draws the map |
| `shim/n64_audio.c` | Sound through libdragon's audio buffers, mixed on the game's thread |
| `shim/n64_compat.h` | Included ahead of the game's and the common shim's sources: sends `fopen()` to the cartridge's file system, and makes `gzopen()` say there's no saving |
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
- **Sound.** 16-bit stereo at 22050 Hz. There are no threads, so the sound is mixed on the game's thread: whenever the game draws a frame, and while it waits for the next one. A wait only mixes a buffer if one fits in the time left. Mixing the music takes about a quarter of the CPU.

## Testing

`test/run.sh` runs a test script in ares:

```sh
ports/n64/test/run.sh script.txt
```

It builds `build-n64/meritous-test.z64` with the script in its file system as `TEST.TXT` (see [scripted testing](../README.md#scripted-testing)). It runs that with the sound muted and the Expansion Pak in, and keeps running when its window isn't in front. The game's log goes to the IS-Viewer, which ares prints. `run.sh` puts the log (`MERITOUS.LOG`) and the screenshots in `build-n64/test-out`. `TIMEOUT` (seconds, default 300) stops a run that hangs. `ARES_ARGS` adds ares options; `--setting Nintendo64/ExpansionPak=false` tries the game without the Expansion Pak.

Commands for the N64:

| Line | Action |
|---|---|
| `<ms> m` | Log the memory in use (program, heap, deepest stack), the monsters and the gems lying around |
| `<ms> a` | Log how often the sound ran dry, and the loudest sample since the last `a` |
| `<ms> p` | Log where the time went since the last `p`: screen updates, waiting, the game, and the sound mixing within those |
| `<ms> r 1` / `<ms> r 0` | Start or stop checking each frame's map, drawn by the RDP, against a CPU redraw; `r 0` logs the result |

## Tested

In ares v148 on macOS, by script:
- The title screen, a new game and play, with music. Frames come every 33 ms when walking.
- The map drawn by the RDP matched a CPU redraw in every frame checked, including frames with an odd scroll.
- The framebuffer on display matched the frame through the palette, with black margins.
- Without the Expansion Pak, the message.

Not yet tested: a real N64, the controllers themselves (the scripts press keys), and PAL.
