# Meritous for the Wii

This directory holds the Wii port of Meritous, built with devkitPro's devkitPPC and libogc, for the [Homebrew Channel](https://wiibrew.org/wiki/Homebrew_Channel). It shares the GameCube port's screen, sound and built-in data (`ports/gamecube/shim`), and adds Wii controllers, saving to an SD card or USB drive, and widescreen.

**Status:** playable in Dolphin, with sound, saving and Continue. Not yet tried on a real Wii.

An older Wii port of Meritous exists; this one is built with current tools and includes the fixes made for the other ports here (see [`ports/README.md`](../README.md)).

## Building

`build.sh` runs the build in devkitPro's Docker image ([`devkitpro/devkitppc`](https://hub.docker.com/r/devkitpro/devkitppc)):

```sh
ports/wii/build.sh           # build-wii/meritous-wii.zip, and build-wii/boot.dol
ports/wii/build.sh clean
```

With devkitPro's `wii-dev` installed (and `DEVKITPRO` set), `make -f Makefile.wii` works directly.

## Running

Unzip `meritous-wii.zip` to the root of an SD card or USB drive, which puts the game in `apps/meritous` (`boot.dol`, `meta.xml` and `icon.png`), and start it from the Homebrew Channel. The game's data is inside `boot.dol`.

In Dolphin, open `build-wii/boot.dol`, or run `ports/wii/test/run.sh`. Dolphin's virtual SD card (Config > Wii > SD card) holds the saves.

## Controls

Every Wii controller works, and GameCube controllers too, in any port. The game's prompts (`src/keynames.h`, built with `MERITOUS_PORT_KEYNAMES`) name the buttons of the controller used last, and the help file has this table:

| | GameCube controller | Classic Controller | Wii Remote, sideways | Wii Remote + Nunchuk |
|---|---|---|---|---|
| Move | stick or D-pad | left stick or D-pad | D-pad | stick or D-pad |
| Charge the PSI circuit | A or R | a, R or ZR | 2 | B or Z |
| Activate, read, confirm | B | b | 1 | A |
| Map | X or Z | x or − | A | C |
| Help | Y | y | − | − |
| Quit to the title, close | Start | + | + | + |
| Pause | L | L or ZL | B | 1 |

The Home button (on the Wii Remote or the Classic Controller) and the console's Reset button return to the Homebrew Channel; the Power buttons switch the Wii off. As on the other consoles, + or Start on the title screen selects the option rather than quitting.

A Wii Remote without a Nunchuk is held sideways, D-pad on the left, like a NES controller. With a Nunchuk, it's held pointing at the screen. The Classic Controller Pro works like the Classic Controller. With no controller connected (a Wii Remote turns itself off after a while), the game pauses and asks for one; a button wakes a Wii Remote, and the pause button then resumes.

## Saving

Saves go on the SD card or USB drive, in the folder the game was started from (normally `apps/meritous`), as `SaveFile.sav`. If the game wasn't started from one (as in Dolphin), they go in `apps/meritous` if it exists, else `meritous`, on the SD card, then a USB drive. With storage to spare, the Wii uses the game's normal saves, about 600 KB, rather than the compact ones made for memory cards; a save is written as `SaveFile.sav.new` and renamed when it's complete, so an interrupted save leaves the previous one. Without an SD card or USB drive the game still plays, and says so on the title screen and when asked to save. The save folder is found at start-up, so a card put in later isn't used until the game is restarted.

## How the port works

| File | What it does |
|---|---|
| `shim/wii_sys.c` | Start-up, files and saves, controllers, the Home, Reset and Power buttons, the prompts' button names, test hooks. |
| `shim/wii_compat.h` | Included ahead of the game's and the common shim's sources: sends `fopen()` and `gzopen()` to the built-in data or the save folder. |
| `helpfile.txt` | The help file, with the controller table. |
| `meta.xml`, `mkicon.py` | The Homebrew Channel's description, and its 128x48 icon, made from the title logo. |
| `../gamecube/shim/gc_video.c`, `gc_audio.c`, `gc_common.c` | Screen, sound, built-in data and timing, as on the GameCube. |

Notes:

- **Widescreen.** On a Wii set to 16:9, the picture is drawn into the middle three quarters of the image, with black bars at the sides, so the game keeps its 4:3 shape on a widescreen TV.
- **Controllers.** `WPAD_Probe` tells which extension a Wii Remote has, so each remote is read as a Classic Controller, a Remote with a Nunchuk, or a Remote alone. Sticks give direction keys from their angle and distance from the centre, with some hysteresis so they don't chatter.
- **Memory.** The game uses about 11 MB in play, of the Wii's 88 MB.

## Testing

`test/run.sh` works like the GameCube's (see [its README](../gamecube/README.md#testing)), with a Dolphin user folder of its own, `build-wii/dolphin-user`, whose virtual SD card is kept between runs. The commands are the same, without `z`, plus:

| Line | Action |
|---|---|
| `<ms> c <n>` | Treat controller kind `n` as the last used (0 GameCube, 1 Classic, 2 Wii Remote, 3 Wii Remote with Nunchuk), to check the prompts |

## Tested

In Dolphin 2609 on macOS, by script: the title screen, a new game, saving to the SD card, Continue, and the prompts for each kind of controller. Every frame is shown for two refreshes, the sound never ran dry, and Dolphin's default 16:9 setting gives the 4:3 picture with bars. Not yet tested: a real Wii, the controllers themselves (the scripts press keys, not buttons), USB drives, and a Wii set to 4:3.
