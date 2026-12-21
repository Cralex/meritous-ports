# Ports of Meritous

This directory holds ports of Meritous to systems that have no SDL 1.2:

| Port | Directory | Build | Output |
|---|---|---|---|
| MS-DOS (DJGPP), DOSBox | [`dos/`](dos/README.md) | `make -f Makefile.dos` | `build-dos/meritous/` |
| Sega Dreamcast (KallistiOS) | [`dreamcast/`](dreamcast/README.md) | `ports/dreamcast/build.sh` | `build-dc/meritous.cdi` |
| Classic Mac OS, PowerPC (Retro68) | [`macos/`](macos/README.md) | `ports/macos/build.sh` | `build-mac/Meritous.dsk` |
| Nintendo GameCube (devkitPPC, libogc) | [`gamecube/`](gamecube/README.md) | `ports/gamecube/build.sh` | `build-gc/meritous.dol` |
| Nintendo Wii (devkitPPC, libogc) | [`wii/`](wii/README.md) | `ports/wii/build.sh` | `build-wii/meritous-wii.zip` |
| Sony PlayStation 2 (ps2sdk, gsKit) | [`ps2/`](ps2/README.md) | `ports/ps2/build.sh` | `build-ps2/meritous.elf` |
| Nintendo 64 with the Expansion Pak (libdragon), experimental | [`n64/`](n64/README.md) | `ports/n64/build.sh` | `build-n64/meritous.z64` (SRAM saves), `build-n64/meritous-flash.z64` (FlashRAM), `build-n64/meritous-compat.z64` (without the RSP, for RetroArch's N64 cores) |
| Nintendo DSi and 3DS in DSi mode (devkitARM, libnds, calico), experimental | [`nds/`](nds/README.md) | `ports/nds/build.sh` | `build-nds/meritous.nds` |

The game code in `src/` is shared with the original SDL version. It still calls SDL 1.2, SDL_image, SDL_mixer and zlib; each port supplies those calls. The changes to it are:

- Data file names shortened to 8.3 (see [the DOS README](dos/README.md#83-file-names)).
- Compact saved games (`savedelta.c`), compiled in only with `MERITOUS_COMPACT_SAVE`, as on the Dreamcast, GameCube and N64. Other builds save as before. See [the Dreamcast README](dreamcast/README.md#saving). With `MERITOUS_COMPACT_BASELINE` (the N64), the new dungeon it compares saves against is kept compressed; see [the N64 README](n64/README.md#saving).
- Prompts that name keys come from `keynames.h`, so a build can name gamepad buttons instead (`MERITOUS_DREAMCAST_BUTTONS`), or ask the port for the buttons of the controller in use (`MERITOUS_PORT_KEYNAMES`, on the Wii and PS2). The prompts pass the names as `%s` arguments. Other builds show the original text.
- On the consoles, the title screen says when the game can't be saved, and offers Continue as soon as a card with a save goes in (`MERITOUS_SAVE_WARNING`, `port_save_warning`); and the game pauses while no controller is connected (`MERITOUS_CONTROLLER_WARNING`, `port_controller_warning`). Other builds are unchanged.
- Less memory, for the N64: the title screen's ripple table (1.2 MB) moved from the stack to the heap, made only while the title is up; monster records shrank from 108 bytes to 68, allocated in blocks (about 600 KB less in play); and a monster's `move_dir` is set when it's created (it was left unset until its first wander).
- Loading and saving screens redraw the bar at most every 100 ms, as in the GCW Zero port ([zear/meritous](https://github.com/zear/meritous)); they redrew for every hundred rooms or monsters, which on slow machines took longer than the work.
- With `MERITOUS_PAUSE_MUSIC` (the N64), the music pauses while the game saves and while it builds or loads a dungeon, leaving a slow CPU the time mixing it takes (`Mix_PauseMusic` and `Mix_ResumeMusic`, added to the shared mixer). The title screen's music resumes once the dungeon is ready; a failed load returns to the title screen, which starts its music again.
- The help screen draws only the visible edges of its box's nested rectangles, and moves its cursor every 30 ms whatever the drawing took. On the N64, filling all seven rectangles took longer than everything else, so the cursor moved about six times slower than on a PC.
- `DrawCircleEx` skips rows off the screen and takes its square roots in integers, drawing the same pixels: the ending's rings, up to 600 pixels across, took 90 ms a frame on the DSi, whose ARM9 does floating point in software.
- Distances (`PlayerDist`, `dist`) are taken in integers too (`isqrt`), with the same results: on the DSi, after the cursed seal, the 600 or so curses heading for the player spent 10 to 20 ms a frame on them.
- With `MERITOUS_FAST_STEERING` (the DSi), monsters heading for a door in another room step towards it without trigonometry. Steps can round differently from the original's, so monsters off the screen can move slightly differently; only a port that needs the time uses it. After the seal, the curses take 7 ms a frame on the DSi instead of 15 to 30.
- With `MERITOUS_PORT_HUD`, the ending tells the port what each frame is (`port_ending_frame`: the story's text, the credits, or the opening fly-over), and so does easy mode's last picture, so the DSi can lay them out for its two screens.
- A port can draw the map with its graphics chip (`MERITOUS_PORT_HWBLIT`; `port_hw_begin` and `port_hw_end` around `DrawLevel`'s work), as the N64 does.
- Fixes for problems that matter on a 16 MB machine, or when a dungeon is generated again from its seed. Each new game leaked the room connections of failed generation attempts (about 250 KB), reloaded the monster sprites, and dropped the previous game's enemy-location lists. The room-distance cache was never cleared, so it kept growing, and later games in a session used distances from earlier dungeons. The "place of power" search started from the previous dungeon's room.
- The checkpoint map (when teleporting) read `rooms[-1]` for every square outside a room, and when no checkpoint was in view it treated those squares as the selected checkpoint, so on some builds the empty background flashed. It now skips squares outside rooms. The screen drawing also read `rooms[-1]` there (`GetVisited`), with no visible effect; it no longer does.
- A saved game that can't be loaded (missing, damaged, or from an incompatible version) no longer quits the game. The whole save is checked before anything is built from it (a normal save is read into memory once, so zlib checks its length and CRC; a compact save is decoded once to check its own), and if it fails, the game says so and returns to the title screen, where a new game can be started.
- The credits. Commas were missing after "Beta testing: Wervyn" and the music credits, so the last 14 entries ran together into one line, mostly off the screen; each now has its own line. And "Goose/CéDA" has an é (Latin-1), which `draw_text` read as a negative character and used to index before the font, also in the help file; characters outside ASCII are now drawn as the nearest letter the font has (`font_glyph`). The music credits' names now start in the same column as the others'.
- The ending frees what it doesn't use before it starts: the monsters and the lists of where they were (`DestroyThings`), and the dungeon kept for saving (`sd_forget_baseline`). Its own pictures (2 MB, including the 1280x960 circuit) are freed when it ends, and the circuit when its flashes are over; before, they were kept until the game quit. With `MERITOUS_ENDING_LOW_MEMORY` (the N64), the circuit is kept as rows in blocks of their own, since there's no free 1.2 MB block by then, and each flash copies its 640x480 part from them.
- The last two bosses' sprites. Their backgrounds are black, and the original made black transparent for them; the version this started from ([bart9h/meritous](https://github.com/bart9h/meritous)) loads all four bosses' sprites in one place, with white transparent, so the final boss showed a black square over its dark grey aura. Black is transparent for them again.
- Checkpoint tiles. The generator puts one in the middle of a randomly picked room in each square of an 8x8 grid. It could pick the starting room, which already has one, putting a second right under the player (about 1 dungeon in 8), and it replaced any save point, compass, upgrade or summon tile in the middle of a room (about one per 4 dungeons). The tile now goes beside such a tile, and the starting room gets none. Nothing else in the dungeon changes. Compact saves made before the fix regenerate their dungeon the original way (`legacy_checkpoints`; see [the Dreamcast README](dreamcast/README.md#saving)).

## Layout

```
ports/
├── common/
│   ├── shim/          the SDL replacement shared by every port
│   └── third_party/   libxmp-lite, stb_image, zlib
├── dos/
│   ├── shim/          DOS backend: VESA video, Sound Blaster, keyboard
│   └── third_party/   CWSDPMI
├── dreamcast/
│   └── shim/          Dreamcast backend: framebuffer, AICA stream, controllers
├── gamecube/
│   ├── shim/          GameCube backend: graphics chip, audio DMA, controllers, memory cards
│   └── test/          Dolphin test runner
├── wii/
│   ├── shim/          Wii backend (with the GameCube's screen and sound): Wii controllers, SD/USB saves
│   └── test/          Dolphin test runner
├── ps2/
│   ├── shim/          PS2 backend: gsKit, audsrv, DualShock, memory card
│   └── test/          PCSX2 test runner
├── n64/
│   ├── shim/          N64 backend: RDP, audio buffers, controllers, SRAM or FlashRAM saves
│   └── test/          ares test runner
├── nds/
│   ├── shim/          DSi backend: both screens, maxmod stream, buttons, SD card saves and music
│   └── test/          melonDS test runner
└── macos/
    ├── shim/          classic Mac OS backend: screen memory, Sound Manager, keyboard
    └── test/          QEMU test runner and its helpers
```

### The common shim

`ports/common/shim/` implements the part of SDL 1.2 that Meritous uses, independently of the platform:

| File | What it does |
|---|---|
| `SDL.h`, `SDL/SDL.h`, `SDL_mixer.h`, `SDL_image.h` | The API the game includes |
| `surface.c` | 8-bit paletted surfaces, color-keyed blits with SDL 1.2 clipping, fills, BMP writer |
| `mixer.c` | SDL_mixer: a 16-channel mixer for the WAV effects and libxmp-lite for the MOD/S3M/XM music (read into memory and loaded from there) |
| `image.c` | `IMG_Load` for the PNGs: decodes them with zlib a row at a time, keeping the sound fed, into the surface's own pixels (no more memory than the image), and leaves any other kind of PNG to stb_image. `port_img_load_rows` loads an image as rows in blocks of their own, for one too large for any single block |
| `events.c` | Event queue, `SDL_PollEvent`, errors, joystick stubs (gamepads are turned into key events) |
| `test.c` | Scripted input and checks for unattended testing |
| `port.h` | The interface between the common code and a backend |

A backend provides the screen (`SDL_SetVideoMode`, `SDL_UpdateRect`, `SDL_SetPalette`), sound output (`port_audio_start` and friends, which feed the common mixer), input (`port_input_poll`), timing (`SDL_GetTicks`, `SDL_Delay`), start-up and shutdown, and a few test hooks. `port.h` describes each one. A new port mostly means writing these, plus a makefile modelled on `Makefile.dos`, `Makefile.dreamcast`, `Makefile.macos`, `Makefile.gamecube` or `Makefile.n64`.

Third-party code, all unmodified:

- [libxmp-lite](https://github.com/libxmp/libxmp) 4.7.4 (MIT): module player, built without IT support, which the game doesn't use.
- [stb_image](https://github.com/nothings/stb) 2.30 (public domain): PNG decoder for any image `image.c` doesn't decode itself.
- [zlib](https://zlib.net) 1.3.1 (zlib licence): compressed save files and PNG decoding.

## Scripted testing

Every port can run a script of timed commands, so it can be checked in an emulator without anyone at the controls. How the script is found differs: the `MERITOUS_SCRIPT` variable on DOS, a `TEST.TXT` on the disc on the Dreamcast, a `TEST.TXT` in the game's folder on the Mac, a `TEST.TXT` built into a test build on the GameCube, Wii, PS2 and N64. Each line is `<ms> <command> [<key>]`, timed from start-up:

| Line | Action |
|---|---|
| `<ms> d <key>` / `<ms> u <key>` | Key down / key up (SDL 1.2 key code, such as 13 for Enter, 32 for Space or 273 for Up) |
| `<ms> s` | Save the screen as `SHOTnn.BMP`, with the palette on display |
| `<ms> v` | Compare the picture on display with the frame and log how many pixels differ |
| `<ms> f` | Log the frames shown so far and a histogram of the intervals between them since the last `f` |
| `<ms> e <shield>` | In play, go to the ending, as when the last boss is beaten. A shield of 30 gives the best ending, anything lower the normal one |
| `<ms> b <mode>` | In play, the final boss: as if the dungeon had been explored and the cursed seal taken, with the player entering the starting room, now the boss's. 0 normal, 1 the best ending's (a shield of 30), 2 easy mode |
| `<ms> x` | In a boss fight, the boss is beaten |
| `<ms> q` | Quit |

Other commands are specific to a backend and described in its README. Dungeon generation takes a different time on every run, so leave a generous gap between starting a new game and the first move.
