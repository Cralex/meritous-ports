# Music

Meritous's music is 13 tracker modules by various composers, and their licences don't allow them to be redistributed, so they aren't included here (as in the [maintained upstream](https://gitlab.com/meritous/meritous)). Without them, the game plays with its sound effects but no music.

To have music, put the original files in this folder before building, under these names. Most can be found on [The Mod Archive](https://modarchive.org), and the checksums identify the exact files the game shipped with:

| File | MD5 |
|---|---|
| `amblight.xm` | `62527c2c36540db199e84c6e138d7c4b` |
| `cave.xm` | `1002848d5cbc6c47cc938f42425d7de3` |
| `cave06.s3m` | `c006d6e9d1bd376b674162afb9facf24` |
| `cavern.xm` | `d4f247af052a8580c48fe8d98622d5b7` |
| `CT_BOSS.MOD` | `b85aabce1d10158b6ed3b7b99f2695d2` |
| `Cv_boss.mod` | `3928053518ddeef0d4a9de4d98d6d6bb` |
| `fear2.mod` | `1a3a43cef4352f57e87304a03158209b` |
| `FINALBAT.s3m` | `78195143564fc0f8cbb5543f799a559a` |
| `Fr_boss.mod` | `8aedc427484fab0cbc178a2744db7049` |
| `ICEFRONT.S3M` | `e0597bb0db35e9734cf6b6f5d262aa0a` |
| `knarkldr.xm` | `2db6a838796901ade9a44a3931b1c6bc` |
| `rpg_bat1.xm` | `2a063bf70f98dc4c684e6976256c1c0d` |
| `Wood.s3m` | `c976c4002f05585aceaa4f1d212738a8` |

The game's credits (in its help file) name the tracks and composers: "Ambient Light" by Vogue of Triton, "Battle of Ragnarok" by Frostbite, "Dragon Cave" by TICAZ, `cavern.xm` (composer unknown), "Caverns Boss", "Forest Boss" and "Catacombs Boss" by Alexis Janson, "Fear 2" by Mick Rippon, "The Final Battle" by Goose/CéDA & iNVASiON, "Ice Frontier" by Skaven/FC, "KnarkLoader 1.0" by Rapacious, "RPG-Battle" by Cyn, and "Metallic Forest" by Joseph Fox.

Any other MOD, S3M or XM file works too, under one of those names. Files placed here are ignored by git (see `.gitignore`), so they can't be committed by mistake. Every port's build packs whatever is in this folder, so don't share a build made with the original music. The DSi is the exception: its build leaves the music out and plays the files from the SD card instead (copied to `meritous/music`), unless it's built with `MUSIC=rom`; see [the DSi README](../../ports/nds/README.md#music).
