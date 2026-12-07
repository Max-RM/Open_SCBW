#!/usr/bin/env python3
"""Capture an Android crash from a USB device and symbolize native frames.

Typical use:

    py scripts/adb_crash.py --launch      # start the app, reproduce, press Enter

The raw logcat, the crash buffer and the symbolized trace land in
build-native/crash/. Native frames are resolved against
build-native/symbols/<abi>/libopenbw.so, which is produced by

    $env:STARDROID_NATIVE_SYMBOLS = '1'
    py scripts/build_native_engine.py arm64-v8a
"""
import os,pathlib,shutil,subprocess,sys,time
ROOT=pathlib.Path(__file__).resolve().parents[1]
PACKAGE='org.openscbw.android'
ACTIVITY=PACKAGE+'/.MainActivity'
ABIS=('arm64-v8a','armeabi-v7a','x86_64','x86')

def find_adb():
    for candidate in (os.environ.get('ADB'),shutil.which('adb')):
        if candidate and pathlib.Path(candidate).is_file():return pathlib.Path(candidate)
    for base in (os.environ.get('ANDROID_SDK_ROOT'),os.environ.get('ANDROID_HOME'),
                 str(pathlib.Path(os.environ.get('LOCALAPPDATA',''))/'Android/Sdk')):
        if base:
            path=pathlib.Path(base)/'platform-tools'/'adb.exe'
            if path.is_file():return path
    raise SystemExit('adb not found; set ADB or ANDROID_SDK_ROOT')

def find_ndk_stack():
    for base in (os.environ.get('STARDROID_NDK'),os.environ.get('ANDROID_NDK_ROOT')):
        if base and (pathlib.Path(base)/'ndk-stack.exe').is_file():return pathlib.Path(base)/'ndk-stack.exe'
    roots=[ROOT/'.tools',pathlib.Path(os.environ.get('LOCALAPPDATA',''))/'Android/Sdk'/'ndk']
    for root in roots:
        if not root.is_dir():continue
        found=sorted(root.glob('**/ndk-stack.exe'),key=lambda p:p.stat().st_mtime,reverse=True)
        if found:return found[0]
    return None

def abi_of(props):
    line=props.get('ro.product.cpu.abilist','') or props.get('ro.product.cpu.abi','')
    for abi in [x.strip() for x in line.split(',') if x.strip()]:
        if abi in ABIS:return abi
    return None

def main():
    adb=find_adb();serial=None;launch=False;wait=3
    args=sys.argv[1:]
    while args:
        arg=args.pop(0)
        if arg=='--launch':launch=True
        elif arg=='--serial':serial=args.pop(0)
        elif arg=='--wait':wait=float(args.pop(0))
        else:raise SystemExit('Unknown argument: '+arg)
    devices=[line.split()[0] for line in
             subprocess.run([str(adb),'devices'],capture_output=True,text=True).stdout.splitlines()[1:]
             if line.strip() and line.split()[1]=='device']
    if not devices:raise SystemExit('No authorized USB device; enable USB debugging and confirm the prompt.')
    if serial is None:
        if len(devices)>1:raise SystemExit('Several devices: pass --serial <id> (one of %s)'%', '.join(devices))
        serial=devices[0]
    def shell(*command):
        return subprocess.run([str(adb),'-s',serial,'shell',*command],capture_output=True,text=True).stdout
    props={}
    for line in shell('getprop').splitlines():
        if ':' in line:
            key,value=line.split(':',1)
            props[key.strip('[] ')]=value.strip()[1:-1] if value.strip().startswith('[') else value.strip()
    abi=abi_of(props)
    print('device   :',serial)
    print('model    :',props.get('ro.product.model','?'),props.get('ro.build.version.release','?'))
    print('sdk      :',props.get('ro.build.version.sdk','?'),' abi:',abi or '?')
    out=ROOT/'build-native'/'crash';out.mkdir(parents=True,exist_ok=True)
    stamp=time.strftime('%Y%m%d-%H%M%S')
    subprocess.run([str(adb),'-s',serial,'logcat','-c'],capture_output=True)
    if launch:
        shell('am','force-stop',PACKAGE)
        shell('am','start','-W','-n',ACTIVITY)
        print('App started; reproduce the crash in the next seconds.')
    try:
        input('Reproduce the crash, then press Enter here...')
    except EOFError:
        time.sleep(wait)
    raw=out/('logcat-%s.log'%stamp)
    raw.write_text(subprocess.run([str(adb),'-s',serial,'logcat','-d','-v','threadtime'],
                                  capture_output=True,text=True,errors='replace').stdout,encoding='utf-8')
    crash=out/('crash-%s.log'%stamp)
    crash.write_text(subprocess.run([str(adb),'-s',serial,'logcat','-d','-b','crash','-v','threadtime'],
                                    capture_output=True,text=True,errors='replace').stdout,encoding='utf-8')
    print('raw log  :',raw)
    print('crash log:',crash)
    symbols=ROOT/'build-native'/'symbols'/(abi or '')
    ndk_stack=find_ndk_stack()
    if abi and ndk_stack and (symbols/'libopenbw.so').is_file():
        text=(crash.read_text(encoding='utf-8',errors='replace')
              +raw.read_text(encoding='utf-8',errors='replace'))
        dump=out/('dump-%s.txt'%stamp);dump.write_text(text,encoding='utf-8')
        result=subprocess.run([str(ndk_stack),'-sym',str(symbols),'-dump',str(dump)],
                              capture_output=True,text=True,errors='replace')
        symbolized=out/('symbolized-%s.txt'%stamp)
        symbolized.write_text(result.stdout+result.stderr,encoding='utf-8')
        print('symbolized:',symbolized)
    else:
        print('No symbols for',abi or '?','- rebuild with STARDROID_NATIVE_SYMBOLS=1 to resolve native frames.')
    interesting=[line for line in crash.read_text(encoding='utf-8',errors='replace').splitlines()
                 if any(key in line for key in ('FATAL EXCEPTION','signal ','Abort message','backtrace:','Caused by'))]
    if interesting:
        print('\nHighlights:')
        for line in interesting[-20:]:print(' ',line)

if __name__=='__main__':main()
