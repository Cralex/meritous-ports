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

The game code in `src/` is unchanged except for the data file renames described below. It still calls SDL 1.2, SDL_image, SDL_mixer and zlib. Those calls go to the SDL replacement shared by all ports in `ports/common/shim/` (surfaces, mixer, music, images, events; see [ports/README.md](../README.md)), and to the DOS backend in `ports/dos/shim/`:

| File | What it does |
|---|---|
| `dos_video.c` | Sets a VESA 640×480×256 mode. Uses the linear frame buffer on VBE 2.0, or the 64 KB bank window otherwise, with tear-free double buffering (see below). Palette changes go to the VGA DAC (8-bit DAC when available). |
| `dos_sys.c` | Keyboard interrupt handler that produces SDL key events, `SDL_GetTicks`/`SDL_Delay` via `uclock()`, the log file, and the DOS test hooks. Restores the keyboard, sound card and text mode on exit or crash. |
| `dos_sb.c` | Sound Blaster driver (SB16 16-bit stereo at 22050 Hz, or SB 2.0/Pro 8-bit mono) using an auto-init DMA ring buffer, fed by the common mixer. |
| `dos_compat.h` | Included ahead of every game source file: keeps the sound fed while a game is saved or loaded. |

There's no joystick support on DOS.

Audio is mixed on the main thread. `port_audio_pump()` runs from `SDL_PollEvent`, `SDL_Delay` and `SDL_UpdateRect` and keeps the DMA buffer about 70 ms ahead of the card. The sound card's interrupt handler only acknowledges the card and fills the half-buffer it just played with silence. That way a long pause, such as level generation, goes quiet instead of repeating old audio. Saving and loading compress or expand about 600 KB a byte at a time, with the screen updated only every few thousand records, so `dos_compat.h` (included ahead of the game's sources) wraps `gzputc` and `gzgetc` to pump the audio every 2 KB. Without it, the music broke up while a game was being saved. Images are decoded the same way, a piece at a time with the sound fed in between (`ports/common/shim/image.c`), so loading the title screen or the tiles no longer interrupts the music.

### Smooth, tear-free video

The game draws 30 frames per second, and the shim presents them so that the picture neither tears nor stutters:

- **Double buffering.** On VBE 2.0 cards with video memory for two pages, each frame is copied to the hidden page, and the BIOS switches to it during the vertical retrace (function 4F07h, BL=80h). Other cards copy the frame just after a retrace begins, ahead of the beam.
- **60 Hz in DOSBox.** DOSBox shows its S3 640×480 modes at 70 Hz, where 30 fps can't be paced evenly: frames alternate between two and three refreshes, which looks choppy when scrolling. When the shim finds a "DOSBox" BIOS and a refresh above 65 Hz, it sets the S3 dot-clock PLL to 25.2 MHz, which turns the standard 800×525 timing into 60 Hz. It restores the old clock if the result isn't near 60 Hz. Real hardware is left alone: its clock setup is chip-specific, and VESA BIOSes normally run 640×480 at 60 Hz anyway.
- **Pacing by the display.** When pages are flipped at 55–61 Hz, each flip waits until 1.5 refreshes have passed since the previous one, so every frame is shown for exactly two refreshes. The game's own 33 ms timer then never has to wait, so it can't drift against the display. Locked to the display this way, the game runs at 30.0 fps instead of its nominal 30.3 (about 1% slower).

Besides the third-party code shared by all ports (libxmp-lite, stb_image and zlib, in `ports/common/third_party/`), the DOS port uses, unmodified, from `ports/dos/third_party/`:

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

If the `MERITOUS_SCRIPT` environment variable names a text file, the game runs the commands in it (see [scripted testing](../README.md#scripted-testing) for the common ones). On DOS, `v` reads video memory back through the LFB or the bank window, and two more commands are available:

| Line | Action |
|---|---|
| `<ms> r` | Log the measured refresh rate and the CRTC registers |
| `<ms> a` | Log how many times the sound ran out of mixed audio, and the longest time between two `port_audio_pump()` calls, since the last `a` |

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
