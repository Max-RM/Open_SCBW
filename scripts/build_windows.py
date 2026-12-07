#!/usr/bin/env python3
"""Build the native Windows test frontend (Win32 + GDI, no SDL/OpenGL).

The renderer is the same software compositor used by the Android build:
indexed canvas -> RGBA -> window surface. Only the window/input/present layer
in windows/win32_backend.cpp is platform specific, which makes this build the
reference for the planned Windows-on-ARM port.

Usage:
    python scripts/build_windows.py                 # host x86_64
    python scripts/build_windows.py --arch x86      # 32-bit Windows
    python scripts/build_windows.py --arch arm32    # Windows on ARM (32-bit)
    python scripts/build_windows.py --arch arm64    # Windows on ARM64
    python scripts/build_windows.py --skip-prepare  # reuse native-engine/

The resulting StarDroidTest.exe takes:
    StarDroidTest.exe <data_dir> <map_file> [zerg|terran|protoss] [slot]

Environment:
    STARDROID_WINDOWS_TOOLCHAIN  llvm-mingw root (contains bin/clang++.exe)
    OPENBW_WINDOWS_TOOLCHAIN     accepted as an alias
"""
import argparse
import os
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
CORE = ROOT / 'OpenSCBW_Core'

# llvm-mingw ships every Windows target in one package, so the same compiler
# builds x86/x64/ARM by changing --target.
ARCHES = {
    'x64': 'x86_64-w64-windows-gnu',
    'x86': 'i686-w64-windows-gnu',
    'arm32': 'armv7-w64-windows-gnu',
    'arm64': 'aarch64-w64-windows-gnu',
}


def find_toolchain(explicit):
    candidates = []
    if explicit:
        candidates.append(pathlib.Path(explicit))
    for name in ('STARDROID_WINDOWS_TOOLCHAIN', 'OPENBW_WINDOWS_TOOLCHAIN'):
        if os.environ.get(name):
            candidates.append(pathlib.Path(os.environ[name]))
    for base in (ROOT / '.tools', pathlib.Path('D:/Programs'), pathlib.Path('C:/Programs')):
        if base.is_dir():
            # Prefer the multi-target x86_64 package; the i686 one also builds x86.
            candidates.extend(sorted(base.glob('llvm-mingw-*x86_64*')))
            candidates.extend(sorted(base.glob('llvm-mingw-*i686*')))
            candidates.extend(sorted(base.glob('llvm-mingw-*')))
    for path in candidates:
        if (path / 'bin' / 'clang++.exe').is_file():
            return path
    # Fall back to a compiler already on PATH.
    return None


def run(args, what):
    print('[' + what + '] ' + ' '.join(str(a) for a in args), flush=True)
    subprocess.run([str(a) for a in args], cwd=ROOT, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--arch', choices=sorted(ARCHES), default='x64',
                        help='Windows target architecture (default: x64)')
    parser.add_argument('--toolchain', help='llvm-mingw root (contains bin/clang++.exe)')
    parser.add_argument('--out', help='output directory (default: build-native/windows-<arch>)')
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 1)
    parser.add_argument('--skip-prepare', action='store_true',
                        help='do not re-run scripts/prepare_native.py')
    parser.add_argument('--debug', action='store_true', help='build with -O0 -g instead of -O2 -g')
    args = parser.parse_args()

    triple = ARCHES[args.arch]
    out = pathlib.Path(args.out) if args.out else ROOT / 'build-native' / ('windows-' + args.arch)
    out.mkdir(parents=True, exist_ok=True)

    toolchain = find_toolchain(args.toolchain)
    if toolchain:
        clang = toolchain / 'bin' / 'clang.exe'
        clangxx = toolchain / 'bin' / 'clang++.exe'
    else:
        clang = pathlib.Path('clang')
        clangxx = pathlib.Path('clang++')
    print('toolchain:', toolchain or 'PATH', '->', triple, flush=True)

    stage = CORE / 'native-engine'
    if not args.skip_prepare:
        run([sys.executable, ROOT / 'scripts' / 'prepare_native.py'], 'prepare')

    target = ['--target=' + triple]
    opt = ['-O0', '-g'] if args.debug else ['-O2', '-g']
    common = target + opt + ['-w']

    def cc(*a):
        run([clang] + common + list(a), 'cc')

    def cxx(*a):
        run([clangxx] + common + list(a), 'c++')

    inc = ['-I' + str(stage), '-I' + str(stage / 'ui'), '-I' + str(stage / 'web'),
           '-I' + str(ROOT / 'tests' / 'win32')]
    defines = ['-DOPENBW_ENABLE_UI', '-DOPENBW_NO_SDL_IMAGE', '-DOPENBW_NO_SDL_MIXER',
               '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN',
               '-D_WIN32_WINNT=0x0601', '-DWINVER=0x0601']

    cc(CORE / 'vendor' / 'libsmacker' / 'smacker.c', '-c', '-o', out / 'smacker.o')
    cxx(CORE / 'native-engine' / 'web' / 'play.cpp', *defines, *inc,
        '-std=c++17', '-c', '-o', out / 'play.o')
    cxx(ROOT / 'windows' / 'win32_backend.cpp', *defines, *inc,
        '-std=c++17', '-c', '-o', out / 'backend.o')
    cxx(ROOT / 'windows' / 'gui_main.cpp', *defines, *inc,
        '-std=c++17', '-c', '-o', out / 'gui.o')

    tests_exe = out / 'StarDroidTest.exe'
    run([clangxx] + target +
        [out / 'play.o', out / 'backend.o', out / 'smacker.o',
         '-o', tests_exe, '-static-libstdc++', '-static-libgcc',
         '-lgdi32', '-luser32', '-lwinmm', '-lmsimg32', '-Wl,--stack,16777216'], 'link')
    print('built:', tests_exe, flush=True)

    gui_exe = out / 'OpenSCBW.exe'
    run([clangxx] + target +
        [out / 'gui.o', out / 'backend.o', out / 'smacker.o',
         '-o', gui_exe, '-mwindows', '-static-libstdc++', '-static-libgcc',
         '-lgdi32', '-luser32', '-lwinmm', '-lmsimg32', '-lshell32', '-lole32', '-Wl,--stack,16777216'], 'link')
    print('built:', gui_exe, flush=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
