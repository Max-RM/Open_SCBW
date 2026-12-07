# AGENTS.md

Working notes for agents and developers in this repository. Keep it current:
when a build step, path, or invariant changes, update this file in the same
change.

## What this project is

OpenSCBW is a StarCraft / Brood War port for Android and Windows. The Android app has two layers:

1. a Java Android shell (`OpenSCBW_Android/app/src/main/java/...`) that handles installation,
   imports, menus, saves/replays and system integration;
2. the OpenBW game engine plus the native UI, compiled to shared libraries for
   each ABI (`OpenSCBW_Core/native/`, `OpenSCBW_Android/native-libs/`, `OpenSCBW_Core/vendor/`).

The same native engine and software renderer are also built as:

- a browser/WASM module (`native/generated/wasm_backend.cpp`);
- a Windows desktop test frontend (`windows/win32_backend.cpp`, Win32 + GDI);
- future Windows-on-ARM / DirectX targets (GDI harness is the reference now).

The user communicates in Russian. Answer in Russian unless the request is
explicitly about English documentation.

## Hard rules

- **Never commit game data.** `*.mpq`, imported game assets, saves, replays and
  imported maps are user-owned. They are git-ignored and must stay out of the
  source tree. Only the single bundled test map (`Weave`) is allowed.
- **Never commit build outputs or local tooling.** `build-native/`, `dist/`,
  `.tools/`, `local.properties`, `*.log`, `native-engine/` are ignored.
- **Never commit signing material** (`signing/`, `*.jks`, `*.p12`, `*.keystore`,
  `*.pem`, `.env*`).
- `native-engine/` is **generated**. Do not treat edits there as durable: they
  are overwritten by `scripts/prepare_native.py`. Put lasting engine changes in
  `patches/*.patch`, or in the post-processing steps at the end of
  `scripts/prepare_native.py`. (`native/generated/*` is tracked and is the
  committed output of that pipeline.)
- Preserve the project's existing style: compact Python, C++17, no external
  rendering/runtime dependencies for the native path.

## Environment

Host development is Windows + PowerShell in `D:\GitHub\Open_SCBW`.

- Python: use `py` (`py -3` if a launcher choice matters).
- Java: JDK 17; Android SDK 35 and build-tools 35.0.0.
- Android NDK: 25.x for API 19 targets, 27.x for API 21+. The 32-bit ABI floor
  is **API 19**; do not promise API 14 without the older NDK r16b toolchain.
- Windows C++: llvm-mingw `D:\Programs\llvm-mingw-20241217-msvcrt-x86_64`
  (one package builds x86, x64, arm32, arm64). An i686-only package also exists.
- `.tools/` contains local junctions/links to the NDK, SDK, build-tools,
  Gradle and the source archive. `local.properties` points Gradle at the SDK.
  Both are machine-specific and git-ignored.

The Android build itself pins/downloads into `.tools/`; see
`scripts/build_nearby.py` and `scripts/build_native_engine.py`.

## Directory map

| Path | What lives there |
| --- | --- |
| `OpenSCBW_Android/app/` | Android app (Java shell, resources, manifest). |
| `OpenSCBW_Android/app/src/main/java/org/openscbw/android/` | Java compatibility/bridge layer. |
| `OpenSCBW_Android/app/src/main/assets/native/` | Engine assets shipped in the APK. |
| `OpenSCBW_Core/native/` | Tracked native runtime: `runtime.cpp`, `generated/wasm_backend.cpp`, `generated/software_drawing.h`. |
| `OpenSCBW_Core/native-engine/` | **Generated** OpenBW source tree (patched upstream + project patches). |
| `OpenSCBW_Android/native-libs/<abi>/` | Compiled Android `.so` files consumed by Gradle. |
| `OpenSCBW_Core/patches/` | Ordered patch stack applied by `scripts/prepare_native.py`. |
| `scripts/` | Build, prepare, package and validation tooling. |
| `tests/` | Java/C++/JS regression tests and fixture checks. |
| `OpenSCBW_Core/vendor/libsmacker/` | Smacker video decoder (GPL notice must stay). |
| `windows/` | Win32 + GDI test frontend and its README. |
| `docs/` | Player/developer docs and release notes. |
| `build-native/` | Local build outputs (ignored). |

## Build recipes

### 1. Regenerate the native engine sources

```powershell
py scripts/prepare_native.py
```

This verifies the pinned upstream archive (`OpenSCBW_Core/UPSTREAM.json`) and
`campaign.patch` hashes, applies the ordered patch list in
`scripts/prepare_native.py`, then writes `native/generated/*` and post-processes
`native-engine/` (for example the fixed 128px minimap and the window-surface
size sync). Requires `git` or GNU `patch` on PATH. The patch order in that file
is authoritative; append new patches at the end of the list.

### 2. Build Android native libraries

```powershell
py scripts/build_native_engine.py arm64-v8a
py scripts/build_native_engine.py armeabi-v7a
py scripts/build_native_engine.py x86_64
py scripts/build_native_engine.py x86
# add --skip-prepare to reuse native-engine/
```

ABI targets: `arm64-v8a` and `x86_64` use API 21; `armeabi-v7a` and `x86` use
API 19. NDK discovery honours `STARDROID_NDK`, then `.tools/android-ndk-*`,
then standard SDK installs. Output: `OpenSCBW_Android/native-libs/<abi>/libopenbw.so` and
`libsmacker.so` (stripped, what the APK ships).

For crash triage build an unstripped copy as well:

```powershell
$env:STARDROID_NATIVE_SYMBOLS = '1'
py scripts/build_native_engine.py arm64-v8a
```

That adds `-g` and copies the unstripped libraries to
`build-native/symbols/<abi>/` (ignored by git); `OpenSCBW_Android/native-libs/<abi>/` stays
stripped. Keep the symbols of the exact build that is installed on the device —
addresses only resolve against the same binaries.

### 3. Build the Android APK

```powershell
py scripts/build_nearby.py            # prepare + native libs + Gradle assembleRelease
py scripts/build_nearby.py --skip-engine
py scripts/build_nearby.py --lint     # additionally run lintRelease
```

The Gradle project root is `OpenSCBW_Android/`; it is configured by
`OpenSCBW_Android/app/build.gradle`:

- namespace/applicationId `org.openscbw.android`
- `compileSdk 35`, `buildToolsVersion 35.0.0`
- `minSdk 19`, `targetSdk 24` (Android 4.4 … 7.0 install floor/behaviour)
- `multiDexEnabled true` and `coreLibraryDesugaringEnabled true`
  (`desugar_jdk_libs:2.1.5`, `androidx.multidex:2.0.1`)
- release is debug-signed unless `STARDROID_KEYSTORE` and the password env vars
  are set.
- Convenience launchers live in `scripts/`: `build_android.bat`,
  `build_windows.bat`, `prepare_native.bat`, `build_native.bat`. They run the
  same Python entry points with the repository root as the working directory.

Artifacts land in `OpenSCBW_Android/app/build/outputs/apk/release/app-release.apk` and are
copied to `dist/StarCraft-<version>.apk` with a SHA-256 file.

### 4. Build and run the Windows test frontend

See `windows/README.md` for details.

```powershell
py scripts/build_windows.py                  # x64
py scripts/build_windows.py --arch x86       # 32-bit Windows
py scripts/build_windows.py --arch arm32     # cross-compile, run on device
py scripts/build_windows.py --arch arm64
py scripts/build_windows.py --skip-prepare
```

Output: `build-native/windows-<arch>/StarDroidTest.exe`. Runtime libraries are
linked statically (`-static-libstdc++ -static-libgcc`) so the exe has no
libc++.dll/libunwind.dll dependency and cannot pick up a wrong-bitness DLL.

Run modes:

```powershell
StarDroidTest.exe <data_dir> <map_file> [zerg|terran|protoss] [slot]
$env:OPENBW_HEADLESS = '300'          # simulation-only smoke test
$env:OPENBW_SCREENSHOT = 'shot.ppm'   # render one frame to PPM
$env:OPENBW_UI = '1'                  # include HUD in the screenshot
$env:OPENBW_SELFTEST = '1'; $env:OPENBW_NETTEST = '<n>'; ...
```

## Rendering architecture

- **Shared software core:** `native/generated/software_drawing.h` defines
  `palette_impl`, the `mem_surface` (8-bit indexed or 32-bit RGBA), and the
  factory functions. Both the Android/browser backend and the Windows backend
  include it inside `namespace native_window_drawing`
  (`native/generated/wasm_backend.cpp` keeps only the window/input layer).
- **Backends implement only the platform layer:** window events, input
  translation, presentation, and sound.
  - `native/generated/wasm_backend.cpp` — in-memory framebuffer for
    Android/WASM.
  - `windows/win32_backend.cpp` — Win32 window, top-down 32-bit DIB, GDI
    `BitBlt`, SDL-compatible scancodes, silent sound.
- **Frame composition** happens in `native-engine/ui/ui.h`
  (`ui_functions::update`): clear indexed canvas → tiles → sprites → fog →
  platform draw callback → HUD → blit indexed to RGBA → optional selection
  rectangle → blit RGBA to window surface → present.
- **Fast paths:** `mem_surface::blit` has an opaque indexed→RGBA palette LUT
  path and an opaque RGBA word-copy path. They were verified bit-exact against
  the original per-pixel loop (400 cases) and benchmarked on host. Keep them
  semantics-identical when touching them; blending modes must still use the
  generic path. The Android backend uses this shared header too — do not
  reintroduce a local `mem_surface` with the slow default loop.
- **Android surface:** the native canvas is 640×480 and the `SurfaceView`
  holder is fixed to that size; the GPU compositor scales the 4:3 view
  (`onMeasure`). Input mapping uses `physicalWidth/Height` (the view size, set
  in `onSizeChanged`), not the holder size.
- **Fog and minimap cost (armeabi-v7a):** `draw_fog` tabulates the screen
  column/row tile phase once per frame, skips fully lit cells, and uses
  `memset` for uniform dark.pcx rows. `draw_minimap` resolves one colour per
  map tile and then blits the scaled grid. Keep both paths; they took the
  tablet from ~14 FPS to the game's 42 ms frame limit (~24 FPS).
- **Music:** the Java layer never parses audio containers. `NativeBridge`
  reads the whole asset, `native/audio.h`/`runtime.cpp` parse RIFF/WAV (the
  Blizzard music WAVs have a short non-chunk tail after `data`, which is
  tolerated), and the mixer owns the decoded clip. `musicAsset` /
  `musicThemeBoundary` drive track changes without copying megabytes through
  the Java heap.

### Window surface invariants (important)

The actual client size can differ from the requested size (DPI scaling,
non-client borders, window-manager adjustments). Two mechanisms keep the
logical screen and the surface in sync:

1. `WM_SIZE` recreates the DIB **and** queues a `type_resize` event with the
   real client dimensions.
2. Before creating the per-frame surfaces, `ui.h` re-syncs
   `screen_width/screen_height` (and `view_*`) from the window surface.

Both are required. Without them, `draw_tiles` can compute a destination past
the indexed canvas and crash in `draw_tile<true>` with `0xC0000005`. The ui.h
part is added by `scripts/prepare_native.py`; do not remove it.

## Testing and validation

- Windows engine smoke test:
  `OPENBW_HEADLESS=300 StarDroidTest.exe <data> <map> terran` → must print
  `units=5, minerals=50`, start locations and `OK`.
- Render check: `OPENBW_SCREENSHOT=shot.ppm` (P6) at 1280×800; convert to PNG
  if needed and inspect terrain, Command Center, SCVs and minerals.
- Scripted gameplay/determinism/fog:
  `OPENBW_SELFTEST`, `OPENBW_NETTEST`, `OPENBW_FOGTEST`, `OPENBW_REPCHECK`.
- Android crash triage on a USB device: build the ABI with
  `STARDROID_NATIVE_SYMBOLS=1`, install the matching APK, then run
  `py scripts/adb_crash.py --launch`. It starts `MainActivity`, waits for the
  reproduction, and writes `logcat-*.log`, `crash-*.log` and an `ndk-stack`
  symbolized `symbolized-*.txt` under `build-native/crash/` (all ignored).
  Native frames only resolve against the exact installed build; rebuild the
  APK after switching `STARDROID_NATIVE_SYMBOLS`.
- Java and tooling tests are under `tests/` (for example
  `tests/build_native_host.py`, campaign/roster audits). `VALIDATION.md`
  records the project's validation approach and historical runs.
- Host micro-benchmarks used during renderer work lived in
  `%TEMP%\openbw-bench` (`bench2.cpp`, `bench3.cpp`, `verify.cpp`); they are not
  part of the repository.

## Test data

- A known-working data set is the openbw reference checkout:
  `D:\Projects\StarCraft_Broodwsr-openbw\openbw\data` (`StarDat.mpq`,
  `BrooDat.mpq`, `Patch_rt.mpq`) with maps under `...\openbw\web\maps`
  (`Weave_v1.scx`).
- `D:\Programs\Starcraft_Broodwar` was previously inspected and its files were
  diagnosed as Blizzard installer/SFX payloads rather than readable MPQs, so it
  could not drive the engine. If MPQs must be validated, check for a real MPQ
  header (bytes `MPQ\x1a` at offset 0 of the archive or listfile) before
  spending time on engine debugging. Use the openbw data for functional tests.
- Native libraries refuse or warn on missing data; headless mode is the quickest
  way to tell a data problem from a rendering problem.

## Known pitfalls

- **Java compatibility:** `minSdk 19` means Java 8 language features need
  core-library desugaring, but `java.nio.file` is *not* desugared. Use
  `OpenSCBW_Android/app/src/main/java/org/openscbw/android/FilesCompat.java` instead of
  `java.nio.file` in Android code. Keep new code under API 19 or add guarded
  fallbacks. All `java.nio.file` call sites are migrated through `FilesCompat`,
  and every framework API above API 19 (`AudioTrack`/`AudioFocusRequest`,
  `getSystemService(Class)`, runtime permissions, `lockHardwareCanvas`,
  `PointerIcon`, `Canvas.saveLayer`, …) now has an `SDK_INT` guard or an
  `@TargetApi` helper. `:app:lintRelease` is clean (0 errors); keep it that way.
  Note `Canvas.saveLayer(float…)` / `saveLayerAlpha(float…)` and their `RectF`
  forms are API 21 — for the API 19 path use the legacy
  `saveLayer(RectF, Paint, int)` / `saveLayerAlpha(RectF, int, int)` overloads
  with `Canvas.ALL_SAVE_FLAG`.
- **Gradle `clean` and `local.properties` escaping:** `local.properties` is a
  Java properties file, so a Windows `sdk.dir` written with backslashes loses
  them as escapes (`C:\Users` loads as `C:Users`) and the path becomes
  relative. AGP's `SdkLocator.validateSdkPath` then throws
  `java.io.IOException: Синтаксическая ошибка в имени файла...`
  (`ERROR_INVALID_NAME`) when validating the SDK, which `clean` triggers.
  `scripts/build_nearby.py` writes `sdk.dir` with forward slashes
  (`Path.as_posix()`), which stay absolute on Windows; run the helper script
  instead of hand-editing the file with backslashes.
- **Multidex:** with desugaring and `minSdk < 21`, `multiDexEnabled true` must
  stay in `defaultConfig`, and `androidx.multidex` must be a dependency.
- **`lintVitalRelease` runs during `assembleRelease`:** `app/build.gradle`
  disables `ExpiredTargetSdkVersion` because `targetSdk 24` is deliberate for
  this sideloaded build. Full `:app:lintRelease` now passes with 0 errors and
  19 warnings (all benign: `UnusedAttribute` for API 23+/31+/33+ manifest
  attributes, `GradleOverrides` for the duplicate `uses-sdk` block, icon-shape
  and `ClickableViewAccessibility` advisories).
- **Resources:** adaptive icons live in `mipmap-anydpi-v26`; legacy PNG icons
  are required for API < 26. Theme split: `values/styles.xml` (API 1 fallback)
  and `values-v21/styles.xml` (Material).
- **`OpenSCBW_Core/native-engine` is disposable** but is the actual build input. If you edit
  it by hand, mirror the change in `scripts/prepare_native.py` or a patch, or it
  will vanish on the next regeneration.
- **SDL screenshot path is broken upstream too:** `OPENBW_SCREENSHOT` crashes
  in the prebuilt openbw SDL executable as well. Our GDI/headless screenshot
  path is the reliable one; don't chase that SDL crash unless it blocks you.
- **llvm-mingw runtime:** always link `-static-libstdc++ -static-libgcc` for
  distributed Windows exes. A toolchain `bin` directory on PATH can otherwise
  inject a wrong-bitness `libc++.dll` and the process dies with
  `0xC000007B` (`STATUS_INVALID_IMAGE_FORMAT`).
- **Do not enable OpenGL** for the Windows/ARM work. The GDI harness is
  intentionally simple; DirectX is the intended replacement.
- **Long-standing data question:** the user believes
  `D:\Programs\Starcraft_Broodwar` is a valid full MPQ set. Treat this as an
  open question and verify with an MPQ reader rather than assuming either way;
  don't block engine work on it while `openbw\data` works.

## Current state (update when it changes)

- Repository split: `OpenSCBW_Android/` holds the Android app, `native-libs/` and
  the Gradle root; `OpenSCBW_Core/` holds `native/`, `patches/`, `vendor/` and the
  generated `native-engine/`. The Windows frontend stays in `windows/` until the
  Windows port is finished and `OpenSCBW_Windows/` is created. Convenience
  `.bat` launchers are in `scripts/`.
- Software blit fast paths implemented and verified bit-exact; host benchmark
  at 2400×1080: palette 2.654→0.553 ms, RGBA→framebuffer 3.436→0.154 ms.
- Windows test frontend works in windowed, headless and screenshot modes for
  x64 and x86. ARM32/ARM64 cross-builds compile but have not been run on
  hardware (no device here).
- Windowed crash fixed: `WM_SIZE` now reports the real client size and the
  engine re-syncs to the window surface before drawing.
- Android: `armeabi-v7a` added, `minSdk 19` / `targetSdk 24`, desugaring and
  multidex configured, icons/themes split for old APIs. `scripts/build_nearby.py`
  now builds `arm64-v8a`, `armeabi-v7a`, `x86_64` and `x86`, and produces
  `dist/StarCraft-<version>.apk` (verified: 4 ABIs, minSdk 19, targetSdk 24).
- Galaxy Tab 2 (`armeabi-v7a`, Android 7.1): 640×480 indexed canvas + 4:3
  view, music playback and the fog/minimap/blit optimizations above. A debug
  skirmish holds the 42 ms game-frame budget (tick ≈ 21–33 ms, ~24 FPS) with
  headroom; rendering no longer dominates the frame.
- `OpenSCBW_Core/patches/native-performance87.patch` carries the frame-time work (fog
  tabulation/uniform fills, one-colour-per-tile minimap, shared blit core in
  the Android backend). Append-only, like the rest of the stack.
- Android Java pass is complete: every `java.nio.file` call site goes through
  `FilesCompat`, and all `NewApi` errors for API 19 are resolved with
  `SDK_INT` guards or `@TargetApi` helpers (`NativeAudio` has legacy
  AudioTrack/focus paths, `NativeSurface` guards Canvas/PointerIcon/
  `getSystemService(Class)`, `MainActivity` guards permissions/insets/Ripple,
  `GameDataStorage` guards `Environment`/`android.system.Os`). Full
  `:app:lintRelease` passes: 0 errors, 19 benign warnings.
- The long-term plan is to replace the Java HUD/GUI with native rendering and
  use the Windows harness as the base for Windows-on-ARM (DirectX, no OpenGL).
