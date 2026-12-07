# Meritous for the Nintendo DSi

This directory holds the DSi port of Meritous, built with devkitARM, libnds and calico. It runs in DSi mode only, on a DSi or 3DS, which has 16 MB of memory and a 133 MHz CPU. Started on a DS, or in DS mode (as some flashcarts do), it says it needs DSi mode and stops. The DSi menu shows the game's icon, made from `dat/i/icon.png` by `mkicon.py`. The game draws 640x480 frames, which the port fits onto the two screens.

**Status:** experimental. In melonDS it plays from the title screen to the ending, with sound and music, and saves. It hasn't been tried on a real DSi or 3DS.

## The two screens

The game draws 640x480 frames, and the port arranges each kind of screen for the DS's two 256x192 screens. Where text would be too small at the frames' reduced size, the game tells the port what it's drawing (with `MERITOUS_PORT_HUD`), and the port takes the text as the game draws it and shows it at full size:

- **Play:** the top screen shows the 512x384 middle of the frame at half size. The bottom screen shows the status display, rearranged, and any message.
- **The title screen, the help file and the map** have layouts of their own.
- **The ending's story text:** both screens are one page. The frame's background is scaled to fill it, and the text goes over it at full size, each paragraph rewrapped to 31 columns. Each word keeps the colour of its line, so the lines still fade in one by one (`port_ending_frame`, `ending_page` in `nds_video.c`). nop90's [3DS port](https://github.com/nop90/Meritous-3ds) rewrapped the same text by hand; here the original wording is rewrapped as it's drawn.
- **The credits:** the top screen shows the frame, shrunk. The bottom screen shows the credits scrolling, each as its role and, below it, the name.
- **Easy mode's last picture** ("lol u won the game but ur still a wuss"): the top screen shows it whole, shrunk. Its chat log between the game's author and a tester is too small to read that way, so the bottom screen shows it as text (without the times' "PM", so that it fits). nop90's 3DS port redrew the picture instead.
- **Messages and the bosses' speeches** in play go to the bottom screen at full size, wrapped to 31 columns; a speech's lines are joined into paragraphs first. One too long for the bottom screen starts in a box across the lower part of the top screen and goes on below; the game waits for a key while it's up.
- **Other screens** show the whole frame shrunk on the top screen and its middle at full size on the bottom one.

During the ending's opening fly-over, the top screen shows it shrunk and the bottom screen is dark (by the display's brightness): there's nothing in it to see in detail. The fly-over runs at about 24 frames a second instead of 30.

After the cursed seal, about 600 curses head for the player from all over the dungeon. Off the screen, they step towards doors without trigonometry (`MERITOUS_FAST_STEERING`), which the ARM9 would do in software; frames then take about 35 ms in melonDS, a little over the game's 33. The steps can round differently from the original's, so monsters off the screen can move slightly differently.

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

Saves go in the folder `meritous` on the SD card: the DSi's own card (`sd:`), else a flashcart's (`fat:`). They're the game's normal gzip saves. A save is written under a temporary name and renamed when it's complete. Without a card, the title screen says the game can't be saved. A save takes several seconds: the normal save is about 600 KB, compressed as it's written.

## The lid and the power button

Closing the lid pauses the game until it's opened again, with the backlights off and the sound silent (`lid_pause` in `nds_sys.c`). The console doesn't sleep: with calico's sleep, opening the lid within about half a second of closing it could leave the console asleep for good in melonDS, sometimes until it was closed and opened again, sometimes for ever. Pausing uses more power while the lid is closed, but nothing can keep the game from coming back.

Once a frame the game also lets calico check for the end of the program (`pmMainLoop`): the DSi's power button, or L+R+Start+Select, ends the game, and calico returns to the menu, or switches off if the button is held.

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
| `<ms> R` | As if the DSi's power button had been pressed: the game should exit |

## Tested

In melonDS 1.1 in DSi mode, by script:
- **`MUSIC=rom`:** the title screen's and the first level's music play from the ROM. With one of the two on a DLDI card, that one comes from the card.
- **The default build:** with both on a DLDI card, both play from it. Without a card, the game plays without music and says it can't save.
- **Saving and continuing:** a save point writes `fat:/meritous/SaveFile.sav` on a DLDI card; quitting to the title screen and choosing Continue loads it.
- **The power button:** with the `R` command, the game ends.
- **The lid,** by hand, in melonDS at normal speed: closed and opened 19 times in play, quickly and slowly, the game paused each time and carried on; a sound effect playing as the lid closed paused and resumed with the game. The backlights going off couldn't be seen in melonDS.
- **DS mode:** the game stops at start-up. The test checked the log, not the message on the screen.
- **The final boss** (with the `b` command), normal and easy mode: its speeches, the long ones over both screens, the Divine Seal, and easy mode's last picture with the chat log.
- **Both endings** (with the `e` command; see [scripted testing](../README.md#scripted-testing)): the story's text over both screens, fading in, and the credits on the bottom screen.

Not yet tested: a real DSi or 3DS, the DSi's own SD card, and a save kept from one run to the next (melonDS copies a DLDI card back to its folder only when it closes normally, which a test doesn't do).
