#!/usr/bin/env python3
"""Compile the Android C++ engine, original-asset decoders, and computer opponent."""
import json,pathlib,shutil,subprocess,os,sys
ROOT=pathlib.Path(__file__).resolve().parents[1]
CORE=ROOT/'OpenSCBW_Core';ANDROID=ROOT/'OpenSCBW_Android'
os.environ.setdefault('SOURCE_DATE_EPOCH','1791849600')
abi=sys.argv[1] if len(sys.argv)>1 else 'arm64-v8a'
TRIPLE={'arm64-v8a':'aarch64-linux-android','armeabi-v7a':'armv7a-linux-androideabi',
        'x86':'i686-linux-android','x86_64':'x86_64-linux-android'}
triple=TRIPLE[abi]
# Lowest platform each ABI still runs on: 32-bit ARM/x86 go back to KitKat (19),
# while arm64 and x86_64 did not exist before Lollipop (21).  Building against a
# newer platform than needed would make the library call symbols that older
# devices do not have, so each ABI is compiled for its own floor.
API={'arm64-v8a':21,'armeabi-v7a':19,'x86':19,'x86_64':21}
api=int(os.environ.get('STARDROID_NDK_API',API[abi]))
tools=pathlib.Path(os.environ.get('STARDROID_ANDROID_TOOLS',os.environ.get('OPENBW_ANDROID_TOOLS',ROOT/'.tools')))
windows=os.name=='nt'
def version_key(path):
    return tuple(int(tok) if tok.isdigit() else 0 for tok in path.name.replace('android-ndk-r','').replace('-','.').split('.'))
def ndk_min(path):
    try: return int(json.loads((path/'meta/platforms.json').read_text())['min'])
    except Exception: return 99
def candidates():
    if os.environ.get('STARDROID_NDK'): yield pathlib.Path(os.environ['STARDROID_NDK'])
    yield tools/'android-ndk-r27d'
    yield from sorted(tools.glob('android-ndk-*'),key=version_key,reverse=True)
    for sdk in (os.environ.get('ANDROID_SDK_ROOT'),os.environ.get('ANDROID_HOME'),
                str(pathlib.Path(os.environ.get('LOCALAPPDATA',''))/'Android/Sdk')):
        if sdk and (pathlib.Path(sdk)/'ndk').is_dir():
            yield from sorted((pathlib.Path(sdk)/'ndk').iterdir(),key=version_key,reverse=True)
def pick_ndk():
    seen=set()
    for path in candidates():
        path=path.resolve() if path.exists() else path
        if path in seen or not (path/'meta/platforms.json').is_file(): continue
        seen.add(path)
        if ndk_min(path)<=api: return path
    raise SystemExit('No Android NDK supports API %d; install one with platforms.json min <= %d'%(api,api))
ndk=pick_ndk()
bin=ndk/('toolchains/llvm/prebuilt/windows-x86_64/bin' if windows else 'toolchains/llvm/prebuilt/linux-x86_64/bin')
if windows:
    cxx=bin/'clang++.exe';cc=bin/'clang.exe'
else:
    cxx=bin/(triple+str(api)+'-clang++');cc=bin/(triple+str(api)+'-clang')
# Materialized SDK files may lose executable mode bits; restore the tool directory.
for executable in bin.iterdir():
    if executable.is_file() and not os.access(executable, os.X_OK):
        executable.chmod(executable.stat().st_mode | 0o111)
# The NDK ships one prebuilt Clang per release; derive its resource directory
# instead of hard-coding the version so alternate NDKs keep working.
resource_dir=None
clang_lib=bin.parent/'lib/clang'
if clang_lib.is_dir():
    resource_dir=sorted((p for p in clang_lib.iterdir() if p.is_dir() and p.name.isdigit()),key=lambda p:int(p.name))[-1]
stage=CORE/'native-engine';out=ANDROID/'native-libs'/abi;out.mkdir(parents=True,exist_ok=True)
# Crash triage: keep an unstripped copy for ndk-stack/llvm-addr2line. The APK
# only ships the stripped libraries; symbols live under build-native/symbols.
keep_symbols=os.environ.get('STARDROID_NATIVE_SYMBOLS')=='1'
def run(*args):
    if windows and args[0] in (cc,cxx):
        extra=['--target='+triple+str(api),'-no-canonical-prefixes','-fintegrated-cc1',
               '--sysroot='+str(bin.parent/'sysroot')]
        if resource_dir is not None: extra.append('-resource-dir='+str(resource_dir))
        args=(args[0],*extra,*args[1:])
    subprocess.run([str(x) for x in args],check=True,cwd=ROOT)
# Prepare once before parallel ABI builds; normal standalone builds still prepare.
if '--skip-prepare' not in sys.argv:run(sys.executable,ROOT/'scripts/prepare_native.py')
# Always compile with debug info: the shipped library is stripped afterwards, so
# this costs only build time, and any later crash can be symbolized against the
# exact same code. STARDROID_NATIVE_SYMBOLS=1 also keeps the unstripped copies.
base=[cxx,'-std=c++17','-O2','-g','-fPIC','-Wno-deprecated-declarations']
run(cc,'-O2','-g','-fPIC','-shared',CORE/'vendor/libsmacker/smacker.c','-Wl,-soname,libsmacker.so','-Wl,-z,max-page-size=16384','-o',out/'libsmacker.so')
run(*base,'-shared','-static-libstdc++','-DOPENBW_ENABLE_UI','-DOPENBW_NO_SDL_IMAGE','-DOPENBW_NO_SDL_MIXER','-I'+str(stage),'-I'+str(stage/'ui'),'-I'+str(stage/'web'),CORE/'native/runtime.cpp',CORE/'native/generated/wasm_backend.cpp','-L'+str(out),'-lsmacker','-ljnigraphics','-ldl','-Wl,-z,max-page-size=16384','-Wl,-soname,libopenbw.so','-o',out/'libopenbw.so')
if keep_symbols:
    symbols=ROOT/'build-native'/'symbols'/abi
    symbols.mkdir(parents=True,exist_ok=True)
    for name in ('libopenbw.so','libsmacker.so'):
        shutil.copy2(out/name,symbols/name)
run(bin/('llvm-strip.exe' if windows else 'llvm-strip'),'--strip-unneeded',out/'libopenbw.so',out/'libsmacker.so')
print('Native libraries ready:',abi,'(NDK',ndk.name,'API',api,')')
