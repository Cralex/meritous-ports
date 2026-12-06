# Meritous for the Nintendo DSi

This directory holds the DSi port of Meritous, built with devkitARM, libnds and calico. It runs in DSi mode only, on a DSi or 3DS, which has 16 MB of memory and a 133 MHz CPU. Started on a DS, or in DS mode (as some flashcarts do), it says it needs DSi mode and stops. The DSi menu shows the game's icon, made from `dat/i/icon.png` by `mkicon.py`. The game draws 640x480 frames, which the port fits onto the two screens.

**Status:** work in progress. In melonDS it plays with sound and music, and saves. The ending isn't laid out for the DS yet. It hasn't been tried on a real DSi or 3DS.

## Building

`build.sh` runs the build in the [`devkitpro/devkitarm`](https://hub.docker.com/r/devkitpro/devkitarm) Docker image:

```sh
ports/nds/build.sh             # build-nds/meritous.nds, music from the SD card
ports/nds/build.sh MUSIC=rom   # build-nds/meritous.nds, music in the ROM
ports/nds/build.sh clean
```

With devkitPro installed (`DEVKITPRO` set), `make -f Makefile.nds` works directly.

## Music

The game's music can't be shared (see [`dat/m/README.md`](../../dat/m/README.md)), so there are two ways to have it:

- **From the SD card** (the default build, which can be shared): copy the music files from `dat/m` (`ICEFRONT.S3M`, `cavern.xm` and the rest, under the same names) to a folder `meritous/music` on the SD card, or on a flashcart's card. Without them, the game plays with its sound effects only.
- **In the ROM** (`MUSIC=rom`): the files in `dat/m` are built in. Such a build mustn't be shared. Files on the card still come first.

The rest of the game's data is built into the program, and reading it doesn't depend on how the ROM was started. A DS-mode program has room for 3.5 MB, which the program and that data nearly fill, so the music (2.1 MB) doesn't fit there. With `MUSIC=rom`, it's packed into an archive of its own and linked into the DSi-only part of the program (a `.twl` section, with room for 2.5 MB), which loads into the DSi's extra memory.

## Saving

Saves go in the folder `meritous` on the SD card: the DSi's own card (`sd:`), else a flashcart's (`fat:`). They're the game's normal gzip saves. A save is written under a temporary name and renamed when it's complete. Without a card, the title screen says the game can't be saved.

## Testing

`test/run.sh` runs a test script in [melonDS](https://melonds.kuribo64.net), in DSi mode. It needs the DSi's BIOS, firmware and NAND, dumped from your own DSi or 3DS:

```sh
DSI_FILES=/path/to/dsi/files ports/nds/test/run.sh script.txt
```

It builds `build-nds/meritous-test.nds` with the script built in as `TEST.TXT` (see [scripted testing](../README.md#scripted-testing)). The game's log and screenshots go to `build-nds/test-out`. It switches melonDS's settings to what the test needs and puts them back afterwards.

- **Cards.** melonDS 1.1's DSi SD card doesn't get past calico's SD driver's set-up, so the game finds no `sd:`. `DLDI_FOLDER=<folder>` gives it a homebrew (DLDI) card made from a folder, which it sees as `fat:`. For example, a folder holding `meritous/music` tests the music from the card.
- **Music.** `MUSIC=rom` builds the test ROM with the music in it. The log names where each track came from.
- **DS mode.** `DS_MODE=1` runs the game on a DS instead, where it should refuse to start.

Commands for the DSi:

| Line | Action |
|---|---|
| `<ms> m` | Log the memory in use |
| `<ms> p` | Log where the time went since the last `p` |

## Tested

In melonDS 1.1 in DSi mode, by script:
- **`MUSIC=rom`:** the title screen's and the first level's music play from the ROM. With one of the two on a DLDI card, that one comes from the card.
- **The default build:** with both on a DLDI card, both play from it. Without a card, the game plays without music and says it can't save.
- **Saving:** a save point writes `fat:/meritous/SaveFile.sav` on a DLDI card.
- **DS mode:** the game stops at start-up. The test checked the log, not the message on the screen.

Not yet tested: a real DSi or 3DS, the DSi's own SD card, and continuing from a save on the card. melonDS copies a DLDI card back to its folder only when it closes normally, which a test doesn't do.
