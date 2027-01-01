# DolphinX v1.1.1 (Windows x64)

A small update to DolphinX, a build of Dolphin (created by the Dolphin Emulator Project and its developers) with widescreen profiles, game fixes, NSO GameCube controller support, and Wii–DS connectivity.

**New in 1.1.1**

- Super Smash Bros. Melee (North America): added the game fix that sets "Store EFB Copies to Texture Only" to off, which the Dolphin wiki recommends so that pictures saved in Camera Mode aren't black.
- Super Smash Bros. Melee (North America): the widescreen code now checks the disc version and works on 1.02. In 1.1.0 it was written for version 1.01 only, so on other versions it didn't widen the game and cut off the sides of some screens. Tested on 1.02; the 1.00 part hasn't been tested.
- Setup can now replace a bundled code that a newer DolphinX corrects. Codes you added or edited yourself are still never replaced.
- Correction: the 1.1.0 notes listed an XFB fix for Melee. That version didn't include a Melee game fix, and the setting Melee needs is EFB, not XFB. The XFB fix for Mario Strikers was and is included.
- Source code: the bundled game profiles now keep the line endings their checksums expect. Before this, a copy built from the GitHub source could refuse to install them, depending on Git's line-ending setting. The 1.1.0 download wasn't affected.

**Updating from 1.1.0:** if you keep your `User` folder, open **Tools > DolphinX Game Setup** and apply it once to get both Melee fixes. Settings you've already chosen for a game are kept.

**Everything in DolphinX**

- Bundled widescreen profiles, with targeted HUD, framing, and culling corrections.
- Game-specific visual repairs, including the Chaos Theory repair textures, the Hydro Thunder graphics fix, and fixes for Mario Strikers (XFB) and Super Smash Bros. Melee (EFB).
- First-launch setup with independent choices for widescreen profiles, game fixes and VSync. Reopen it from **Tools > DolphinX Game Setup**.
- Native NSO GameCube controller support with Bluetooth connection, automatic reconnect, analog triggers, rumble, and persistent port assignments.
- Wii–DS connectivity with melonDSX, including the four-slot Private Room interface.
- Dolphin's usage reporting is removed, and its automatic upstream update check is turned off so an upstream update can't replace DolphinX.
- Creator credits for the bundled codes are in `Gecko-code-credits.txt` and `Sys/DolphinX/code-attribution.json`. Entries whose original creator couldn't be identified are marked as such.

Extract the complete ZIP before running `DolphinX.exe`. Windows 10 or 11, 64-bit only. No games, BIOS or keys are included. Your own settings, controllers, saves and memory cards are not part of the package.

Known limit: the Hydro Thunder repair hides the erroneous marker. It does not recreate the missing spray artwork.
