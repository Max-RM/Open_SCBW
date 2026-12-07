#!/usr/bin/env python3
"""Build/sign the local multiplayer APK without Google Play services dependencies."""
import urllib.parse
import hashlib, os, pathlib, re, shutil, subprocess, sys, urllib.request, zipfile
ROOT=pathlib.Path(__file__).resolve().parents[1]
ANDROID=ROOT/'OpenSCBW_Android';CORE=ROOT/'OpenSCBW_Core'
TOOLS=pathlib.Path(os.environ.get('STARDROID_ANDROID_TOOLS',os.environ.get('OPENBW_ANDROID_TOOLS',ROOT/'.tools'))).resolve()
def run(*args,cwd=ROOT): subprocess.run([str(x) for x in args],cwd=cwd,check=True)
def fetch(name,url,sha):
    path=TOOLS/name; TOOLS.mkdir(parents=True,exist_ok=True)
    if not path.exists(): urllib.request.urlretrieve(url,path)
    if hashlib.sha256(path.read_bytes()).hexdigest()!=sha: raise RuntimeError('Checksum mismatch: '+name)
    return path
gradle=TOOLS/'gradle-8.9'
if not gradle.exists():
    archive=fetch('gradle-8.9-bin.zip','https://downloads.gradle.org/distributions/gradle-8.9-bin.zip','d725d707bfabd4dfdc958c624003b3c80accc03f7037b5122c4b1d0ef15cecab')
    with zipfile.ZipFile(archive) as z: z.extractall(TOOLS)
(gradle/'bin/gradle').chmod(0o755)
sdk=TOOLS/'sdk'; sdk.mkdir(exist_ok=True)
for parent,name,source in [('platforms','android-35','android-35'),('build-tools','35.0.0','android-15')]:
    dest=sdk/parent/name; dest.parent.mkdir(exist_ok=True)
    if not dest.exists(): dest.symlink_to(TOOLS/source,target_is_directory=True)
def sdk_root(path):
    """SDK root to write into local.properties, using forward slashes.

    `local.properties` is a Java properties file, so a Windows path written with
    backslashes loses them as escapes: `C:\\Users` loads as `C:Users`, which is
    relative. AGP then canonicalizes it against the project and fails with
    ERROR_INVALID_NAME (0x7B) during SDK validation, notably on `clean`. Forward
    slashes are valid on Windows and keep the path absolute.
    """
    for parent,name in [('platforms','android-35'),('build-tools','35.0.0')]:
        probe=path/parent/name
        if not probe.exists(): continue
        real=pathlib.Path(os.path.realpath(str(probe)))
        if real!=probe: return real.parent.parent
    return path
# The Gradle project root is OpenSCBW_Android/ (settings.gradle includes :app).
(ANDROID/'local.properties').write_text('sdk.dir='+sdk_root(sdk).as_posix()+'\n')
if '--skip-engine' not in sys.argv:
    run(sys.executable,ROOT/'scripts/prepare_native.py')
    for abi in ['arm64-v8a','armeabi-v7a','x86_64','x86']:run(sys.executable,ROOT/'scripts/build_native_engine.py',abi,'--skip-prepare')
assets=ROOT/'build-native/apk-assets'; shutil.rmtree(assets,ignore_errors=True); assets.mkdir(parents=True)
for name in ['native','missions','licenses']: shutil.copytree(ANDROID/'app/src/main/assets'/name,assets/name)
shutil.copyfile(ANDROID/'app/src/main/assets/ATTRIBUTION.txt',assets/'ATTRIBUTION.txt')
for name in ['COPYING','NOTICE.txt']: shutil.copyfile(CORE/'vendor/libsmacker'/name,assets/('libsmacker-'+name))
proxy=[]
for scheme in ['http','https']:
    u=urllib.parse.urlparse(os.environ.get(scheme.upper()+'_PROXY',''))
    if u.hostname:proxy.extend(['-D'+scheme+'.proxyHost='+u.hostname,'-D'+scheme+'.proxyPort='+str(u.port or 80)])
gradle_bin=gradle/'bin'/('gradle.bat' if os.name=='nt' else 'gradle')
run(gradle_bin,*proxy,'--no-daemon','--console=plain','clean','assembleRelease',*(['--offline'] if '--offline' in sys.argv else []),*(['lintRelease'] if '--lint' in sys.argv else []),cwd=ANDROID)
apk=ANDROID/'app/build/outputs/apk/release/app-release.apk'
run('java','-jar',TOOLS/'android-15/lib/apksigner.jar','verify','--verbose','--print-certs',apk)
run(TOOLS/'android-15/zipalign','-c','-P','16','4',apk)
version=re.search(r"versionName '([^']+)'",(ANDROID/'app/build.gradle').read_text(encoding='utf-8'))[1]
out=ROOT/'dist';out.mkdir(exist_ok=True);target=out/('StarCraft-'+version+'.apk');shutil.copyfile(apk,target)
(out/'SHA256SUMS.txt').write_text(hashlib.sha256(target.read_bytes()).hexdigest()+'  '+target.name+'\n')
print(target)
