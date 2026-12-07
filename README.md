# OpenSCBW

**StarCraft and Brood War for Android and Windows, built on the OpenBW engine.**

- Repository: **https://github.com/Max-RM/Open_SCBW**
- Original Android port (StarDroid): **https://github.com/kinopiowarrior/StarDroid** by kinopiowarrior / ToadWarrior
- Game engine: **https://github.com/OpenBW/openbw** (and [heiner/openbw](https://github.com/heiner/openbw))
- Port authors: **Max-RM** and the AI coding agent

OpenSCBW is an unofficial fan port. StarCraft and Brood War are trademarks of
Blizzard Entertainment. **No Blizzard game data is included**; you must own the
game and import your own archives locally.

## Status

- **Android:** playable on real hardware (Galaxy Tab 2, Android 7.1,
  `armeabi-v7a`): menus, campaigns, skirmish, HUD, minimap and music work.
  Builds are produced for `arm64-v8a`, `armeabi-v7a`, `x86_64` and `x86`.
- **Windows:** native C++ frontend (Win32 + GDI) in progress. The engine and the
  shared software renderer already run on Windows; the launcher, in-game HUD and
  menus are being completed.
- The Android package is `org.openscbw.android`. It replaces the old
  `org.openbw.androidtest` package, so imported game data must be imported again
  after installing this build.

## Repository layout

The repository keeps every platform in one branch:

| Path | Contents |
| --- | --- |
| `OpenSCBW_Android/` | Android project: `app/` (Java shell, resources, manifest), `native-libs/` and the Gradle files |
| `OpenSCBW_Core/` | Shared engine core: `native/`, `patches/`, `vendor/`, `UPSTREAM.json`; `native-engine/` is generated here |
| `windows/` | Windows test harness and the `OpenSCBW.exe` frontend |
| `scripts/` | Prepare, build, package and validation tooling (plus `.bat` launchers) |
| `tests/`, `validation/` | Development checks and recorded results |
| `docs/` | Player and developer documentation |

`OpenSCBW_Windows/` will be created when the Windows port is finished; until then
the Windows frontend stays in `windows/` at the root.

## Android features

- StarCraft and Brood War campaigns, briefings, cinematics, saves and replays.
- Custom games with computer opponents and local multiplayer (Bluetooth, optional
  Wi-Fi Direct).
- Classic and Remastered graphics when the imported data provides them.
- Touch, mouse, keyboard and gamepad controls.
- Multiple interface languages, including Russian; imported game data supplies
  translated text and voices.
- Map import (`.scm`, `.scx`, ZIP, RAR) and replay import.
- The bundled community map **Weave**; all other maps come from the player.

## Install (Android)

1. Build or obtain `StarCraft-<version>.apk` and install it. Updating over an
   existing installation of the same package keeps settings and saves.
2. Import your own game data from **App Options → Import game files**. For a
   Classic installation import `StarDat.mpq`, `BrooDat.mpq` and `Patch_rt.mpq`
   (plus `StarCraft.mpq` / `BroodWar.mpq` for campaigns and movies). A complete
   Remastered installation folder can also be imported.
3. Import maps separately. Game archives and saves are user-owned and are never
   part of this repository or the APK.

See the [player guide](docs/PLAYER-GUIDE.md) for details.

## Build

### Android

Requirements: JDK 17, Android SDK 35 with build-tools 35.0.0, Android NDK
(25.x for API 19 targets, 27.x for API 21+), Python 3, and `git` or GNU `patch`.

```powershell
py scripts/prepare_native.py                 # regenerate native-engine from the patch stack
py scripts/build_native_engine.py arm64-v8a  # also armeabi-v7a, x86_64, x86
py scripts/build_nearby.py                   # prepare + all ABIs + Gradle assembleRelease
```

`scripts/build_nearby.py` writes the APK to
`app/build/outputs/apk/release/app-release.apk` and copies it to
`dist/StarCraft-<version>.apk` with a SHA-256 file.

### Windows

```powershell
py scripts/build_windows.py                  # x64
py scripts/build_windows.py --arch x86       # 32-bit Windows
```

Output: `build-native/windows-<arch>/`. `StarDroidTest.exe` is the test harness
(headless, screenshot and self-test modes); `OpenSCBW.exe` is the windowed
frontend. See [windows/README.md](windows/README.md).

### Validation

```powershell
$env:OPENBW_HEADLESS = '300'
StarDroidTest.exe <data_dir> <map_file> terran   # prints units/minerals and OK
```

Java and tooling checks live under `tests/`. `VALIDATION.md` describes the
project's validation approach.

## Credits

- **StarDroid** — the original Android port by **kinopiowarrior / ToadWarrior**,
  <https://github.com/kinopiowarrior/StarDroid>. OpenSCBW is a fork of that work.
- **OpenBW** — the game engine, <https://github.com/OpenBW/openbw>, with
  contributions from heiner and the OpenBW community.
- **OpenSCBW port** — Max-RM and the AI coding agent.
- **libsmacker** — Greg Kennedy and contributors, LGPL 2.1+.
- **PyMS** — Zach Zahos / poiuyqwert, MIT (listfiles and format references).
- **Weave** — Alexandre Coderre-Chabot, CC BY 4.0.

The same text ships inside the APK as `assets/ATTRIBUTION.txt` and is shown in
**App Options → Diagnostics / credits**. Full third-party notices are in
[THIRD_PARTY.md](THIRD_PARTY.md) and `OpenSCBW_Android/app/src/main/assets/licenses/`.

StarCraft, Brood War and related artwork belong to Blizzard Entertainment.
StarCraft Cartooned artwork is by Carbot Animations. This project is not
affiliated with or endorsed by Blizzard Entertainment.
