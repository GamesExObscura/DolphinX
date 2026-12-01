# DolphinX

<p align="center"><img src="Data/Sys/Resources/dolphinx_logo.png" alt="DolphinX" width="160"></p>

DolphinX is a Windows x64 build of the Dolphin GameCube and Wii emulator with bundled widescreen profiles, game-specific visual repairs, native NSO GameCube controller support, and Wii–DS connectivity with [melonDSX](https://github.com/GamesExObscura/MelonDSX).

## Credits

DolphinX is a separate build derived from Dolphin, created by the Dolphin Emulator Project and its developers and contributors. Their work is the foundation of this project, and their copyright notices, license and full commit history are kept. DolphinX is not an official Dolphin release and is not affiliated with or supported by the Dolphin project, so please do not ask them for help with it.

The bundled widescreen and game-fix profiles use Gecko codes written by many members of the Dolphin community. Their names are listed in [Gecko-code-credits.txt](Data/Sys/DolphinX/Gecko-code-credits.txt) and [code-attribution.json](Data/Sys/DolphinX/code-attribution.json). Where the original creator of a code could not be identified, the entry is marked as unattributed rather than given a made-up name. If a code is yours and unattributed, please open an issue and it will be credited. Software notices for the libraries DolphinX ships are in `NOTICES.txt` and the `Licenses` folder.

## Download

Get the latest zip from [Releases](../../releases), extract the **entire** zip into a folder, and run `DolphinX.exe`. Keep the DLLs and the `Sys` folder beside it.

## What's different from Dolphin

- Bundled widescreen profiles, with targeted HUD, framing, and culling corrections.
- Game-specific visual repairs.
- Native NSO GameCube controller support with Bluetooth connection, automatic reconnect, analog triggers, rumble, and persistent port assignments.
- Wii–DS connectivity with melonDSX, including the four-slot Private Room interface.

See the [release notes](RELEASE_NOTES.md) for details.

## Known limits

- Windows x64 only.
- Widescreen profiles are per game. A game without a profile plays as it does in Dolphin.

## What you must provide

No games, BIOS, keys or saves are included. Dump your own from hardware you own.

## Building

Configure and build with CMake and Visual Studio 2022 or newer, as for Dolphin (see Dolphin's build instructions). The Windows build produces `DolphinX.exe`.

## Issues

Bug reports are welcome in this repository's Issues. Please say which game and which controller or melonDSX features were involved.

## License

DolphinX is licensed under the same terms as Dolphin: GPL-2.0-or-later for most files, with per-file licensing given by SPDX tags and described in [COPYING](COPYING). The whole is compatible with GPLv3. Nintendo, GameCube, Wii and Nintendo Switch Online are trademarks of Nintendo. DolphinX is not affiliated with or endorsed by Nintendo.
