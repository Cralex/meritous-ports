# Meritous for DOS

This directory holds the DOS port of Meritous. It builds a 32-bit protected-mode executable with DJGPP that runs on real DOS machines and in DOSBox or DOSBox-X.

## Building

You need a DJGPP cross-compiler. Prebuilt toolchains for Linux, macOS and Windows are available from [andrewwutw/build-djgpp](https://github.com/andrewwutw/build-djgpp/releases). The port was built and tested with its v3.4 release (gcc 12.2.0).

```sh
make -f Makefile.dos DJGPP_PREFIX=/path/to/djgpp/bin/i586-pc-msdosdjgpp-
```

If `i586-pc-msdosdjgpp-gcc` is already on your `PATH`, `make -f Makefile.dos` is enough. The build produces `build-dos/meritous/`, a ready-to-run directory holding `MERITOUS.EXE`, the `DAT` data directory and the documentation. `make -f Makefile.dos zip` also packs it into `build-dos/meritous-dos.zip`.

The regular `Makefile` still builds the SDL 1.2 version for Linux and other systems.

## How the port works

The game code in `src/` is unchanged except for the data file renames described below. It still calls SDL 1.2, SDL_image, SDL_mixer and zlib. On DOS, those calls go to the replacements in `dos/shim/`:

| File | Replaces | What it does |
|---|---|---|
| `SDL.h`, `dos_video.c` | SDL video | Sets a VESA 640×480×256 mode. Uses the linear frame buffer on VBE 2.0, or the 64 KB bank window otherwise, with tear-free double buffering (see below). Provides 8-bit surfaces with color-keyed blits and SDL 1.2 clipping, palette changes through the VGA DAC (8-bit DAC when available), and a BMP writer. |
| `dos_sys.c` | SDL events, timer, joystick | Keyboard interrupt handler that produces SDL key events, `SDL_GetTicks`/`SDL_Delay` via `uclock()`, and joystick stubs (no joystick on DOS). Restores the keyboard, sound card and text mode on exit or crash. |
| `SDL_mixer.h`, `dos_audio.c` | SDL_mixer | Sound Blaster driver (SB16 16-bit stereo at 22050 Hz, or SB 2.0/Pro 8-bit mono) using an auto-init DMA ring buffer. Includes a 16-channel mixer for the WAV effects and libxmp-lite for the MOD/S3M/XM music. |
| `SDL_image.h`, `dos_image.c` | SDL_image | Loads PNGs with stb_image as 8-bit greyscale surfaces. |
| `dos_test.c` | — | Developer aid: scripted key presses, screenshots and checks (see below). |

Audio is mixed on the main thread. `dos_audio_pump()` runs from `SDL_PollEvent`, `SDL_Delay` and `SDL_UpdateRect` and keeps the DMA buffer about 70 ms ahead of the card. The sound card's interrupt handler only acknowledges the card and fills the half-buffer it just played with silence. That way a long pause, such as level generation, goes quiet instead of repeating old audio.

### Smooth, tear-free video

The game draws 30 frames per second, and the shim presents them so that the picture neither tears nor stutters:

- **Double buffering.** On VBE 2.0 cards with video memory for two pages, each frame is copied to the hidden page, and the BIOS switches to it during the vertical retrace (function 4F07h, BL=80h). Other cards copy the frame just after a retrace begins, ahead of the beam.
- **60 Hz in DOSBox.** DOSBox shows its S3 640×480 modes at 70 Hz, where 30 fps can't be paced evenly: frames alternate between two and three refreshes, which looks choppy when scrolling. When the shim finds a "DOSBox" BIOS and a refresh above 65 Hz, it sets the S3 dot-clock PLL to 25.2 MHz, which turns the standard 800×525 timing into 60 Hz. It restores the old clock if the result isn't near 60 Hz. Real hardware is left alone: its clock setup is chip-specific, and VESA BIOSes normally run 640×480 at 60 Hz anyway.
- **Pacing by the display.** When pages are flipped at 55–61 Hz, each flip waits until 1.5 refreshes have passed since the previous one, so every frame is shown for exactly two refreshes. The game's own 33 ms timer then never has to wait, so it can't drift against the display. Locked to the display this way, the game runs at 30.0 fps instead of its nominal 30.3 (about 1% slower).

Third-party code, all unmodified, is in `dos/third_party/`:

- [libxmp-lite](https://github.com/libxmp/libxmp) 4.7.4 (MIT): module player, built without IT support, which the game doesn't use.
- [stb_image](https://github.com/nothings/stb) 2.30 (public domain): PNG decoder.
- [zlib](https://zlib.net) 1.3.1 (zlib licence): compressed save files.
- [CWSDPMI](http://www.delorie.com/djgpp/) r7: DPMI host. The build puts its `CWSDSTUB.EXE` in front of the program, so `MERITOUS.EXE` runs without a separate `CWSDPMI.EXE`.

## 8.3 file names

DOS (and DOSBox without long file name support) only allows 8.3 names, so the data files with longer names were renamed in `dat/`, and the game source updated to match:

| Old name | New name |
|---|---|
| `a/circuitcharge.wav` | `a/circchrg.wav` |
| `a/circuitrecover.wav` | `a/circrcvr.wav` |
| `a/circuitrelease.wav` | `a/circrels.wav` |
| `a/mons0shot.wav` … `a/mons10shot.wav` | `a/m0shot.wav` … `a/m10shot.wav` |
| `a/playerhurt.wav` | `a/plyrhurt.wav` |
| `a/shieldhit.wav` | `a/shldhit.wav` |
| `d/fbossroom.loc` | `d/fbossrm.loc` |
| `d/icon_bitmask.dat` | `d/iconmask.dat` |
| `i/artifacts.png` | `i/artifact.png` |
| `i/boss_icon.png` | `i/bossicon.png` |
| `i/circuits_1.png` | `i/circuit1.png` |
| `i/hidden_monster.png` | `i/hidmonst.png` |
| `i/teleflash.png` | `i/teleflsh.png` |
| `i/wuss_ending.png` | `i/wussend.png` |
| `m/iller_knarkloader_final.xm` | `m/knarkldr.xm` |

## Scripted testing

If the `MERITOUS_SCRIPT` environment variable names a text file, `dos_test.c` reads commands from it, each timed in milliseconds from start-up:

| Line | Action |
|---|---|
| `<ms> d <key>` / `<ms> u <key>` | Key down / key up (SDL 1.2 key code, such as 13 for Enter or 273 for Up) |
| `<ms> s` | Save the screen as `SHOTnn.BMP` with the palette on display |
| `<ms> v` | Read video memory back and log how many bytes differ from the frame (checks the LFB and banked copies) |
| `<ms> f` | Log the number of frames shown so far and a histogram of the intervals between them since the last `f`, to measure the frame rate and pacing |
| `<ms> r` | Log the measured refresh rate and the CRTC registers |
| `<ms> q` | Quit |

Reports go to `MERITOUS.LOG`. Setting `MERITOUS_AUDIODUMP` to a file name also saves the mixed audio as raw PCM (16-bit stereo at 22050 Hz on an SB16, or 8-bit unsigned mono at 22222 Hz on older cards). For example:

```
14000 d 13
14100 u 13
22000 s
22000 v
22000 f
32000 f
32500 q
```

```sh
dosbox-x -fastlaunch -c "mount c build-dos/meritous" -c "c:" \
         -c "set MERITOUS_SCRIPT=TEST.TXT" -c "MERITOUS" -exit
```

This makes it possible to check the port in DOSBox-X without anyone at the keyboard.

## Tested

Tested in DOSBox-X 2026.10.01 on macOS:

- Default settings (S3 VESA with LFB, SB16, `cycles=auto`, 16 MB): the logo, title screen, new game, movement, map, help, quit prompt, PSI circuit sound, saving and Continue all work. Video memory matches the frame exactly, and 12 MB of memory is enough. The display runs at 60 Hz with page flipping, and nearly every gameplay frame is shown for exactly two refreshes (a few longer frames appear when DOSBox's emulation briefly slows down).
- `machine=vesa_nolfb` (banked VESA) with `sbtype=sbpro2` (8-bit DSP 3.x): video memory matches the frame exactly, frames are paced the same way, and 8-bit mono audio plays.
- `machine=vesa_oldvbe` (VBE 1.2, no page flipping): frames are copied after a retrace and paced by the timer, and nearly all of them still last two refreshes.
- No `BLASTER` variable, or one pointing at the wrong port: the game runs silently (a wrong port is reported at exit).

It has not been tested on real DOS hardware.
