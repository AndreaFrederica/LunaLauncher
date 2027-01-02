"""Build the game-only JNI libraries and package the reviewed ABI runtime."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from zipfile import ZipFile, ZIP_DEFLATED

abi = sys.argv[1]
am = Path(os.environ['LUNA_AMETHYST_ROOT']).resolve()
runtime = Path(os.environ['LUNA_ANDROID_RUNTIME_ROOT']).resolve() / 'runtime'
source = am / 'app_pojavlauncher/src/main/jni'
target = {'x86_64':'x86_64', 'arm64-v8a':'aarch64'}[abi] + '-linux-android26'
bin_dir = Path(os.environ['NDK_HOME']) / 'toolchains/llvm/prebuilt/windows-x86_64/bin'
app = Path('neo-ui/src-tauri/gen/android/app')
native = app / 'qtNative' / abi / abi
assets = app / 'src/main/assets'
work = Path('android/build/game') / abi
work.mkdir(parents=True, exist_ok=True)
native.mkdir(parents=True, exist_ok=True)
assets.mkdir(parents=True, exist_ok=True)
flags = ['--target='+target, '-O2', '-fPIC', '-shared', '-Wl,-z,defs,-z,max-page-size=16384', '-landroid', '-llog', '-ldl']
# Use the upstream EGL and input implementations with the public Android loader.
# No vendor driver namespaces, process interception or JVM hooks are needed.
egl = (source / 'egl_bridge.c').read_text()
egl = '\n'.join(line for line in egl.splitlines() if 'androidnsbypass/' not in line)
egl = egl[:egl.index('static struct android_namespace_t')] + egl[egl.index('static void set_vulkan_ptr'):]
(work/'egl.c').write_text('#include <android/api-level.h>\n#include <inttypes.h>\n'+egl)
bridge = (source/'input_bridge_v3.c').read_text()
for call in ['hookExec(vmEnv);','installLwjglDlopenHook(vmEnv);','installEMUIIteratorMititgation(vmEnv);']:
    bridge = bridge.replace(call,'')
utils = (source/'utils.c').read_text()
bridge = bridge.replace('nativeSetWindowAttrib failed: %i','nativeSetWindowAttrib failed')
bridge += utils[utils.index('jstring convertStringJVM'):utils.index('JNIEXPORT void JNICALL Java_net_kdt_pojavlaunch_utils_JREUtils_setupBridgeSurfaceAWT')]
(work/'input.c').write_text(bridge)
files = ['ctxbridges/gl_bridge.c','ctxbridges/egl_loader.c','ctxbridges/osmesa_loader.c',
         'ctxbridges/osm_bridge.c','ctxbridges/swap_interval_no_egl.c','environ/environ.c']
subprocess.run([bin_dir/'clang.exe',*flags,'-I',source,'-I',source/'include',work/'egl.c',work/'input.c',
                'android/neo/game.c',*[source/f for f in files],'-o',native/'libpojavexec.so'],check=True)
adapter = Path('android/adapter/src/main/cpp')
subprocess.run([bin_dir/'clang++.exe',*flags,'-std=c++20',adapter/'luna_android_compat.cpp',adapter/'luna_android_jre.cpp',
                '-o',native/'liblunajvm.so'],check=True)

manifest = json.loads((runtime/'asset-manifest.json').read_text())
entries = manifest['abis'][abi]
with ZipFile(assets/'luna-runtime.zip','w',ZIP_DEFLATED,compresslevel=1) as out:
    for group in ('jre','lwjgl','openal','licenses'):
        for record in (manifest['licenses'] if group=='licenses' else entries[group]):
            path = record['path']
            if group=='lwjgl' and '3.3.3' not in path: continue
            if group=='jre' and path.startswith('jre/'): continue
            src = (runtime if group=='licenses' else runtime/abi) / path
            data = src.read_bytes()
            if hashlib.sha256(data).hexdigest()!=record['sha256']: raise ValueError(path)
            if group in ('openal','lwjgl') and path.endswith('.so'):
                shutil.copy2(src, native/src.name)
            else:
                if path not in out.NameToInfo: out.write(src,path)
    for license_file in Path('android/neo/licenses').glob('*.txt'):
        out.write(license_file, 'licenses/'+license_file.name)
    out.write(am/'LICENSE','licenses/Amethyst-LICENSE')
(assets/'runtime-id').write_text(hashlib.sha256((assets/'luna-runtime.zip').read_bytes()).hexdigest())

# FCL provides the two GLES implementations as prebuilt Android libraries.
fcl = Path(os.environ['LUNA_FCL_ROOT']) / 'FCL'
def checked(path, digest):
    if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        raise ValueError(f'Unrecognized renderer build: {path}')
    return path
legacy = checked(fcl/'src/main/jniLibs'/abi/'libgl4es_114.so', {
    'arm64-v8a':'3dbcc87baae1436f2affb923eda053d7e256f0aa032654452e2b2092566f6b24',
    'x86_64':'eba6fa929bfde45afa60ea92788493ffa5f0ebe635b482452447d0631bd5811f'}[abi])
shutil.copy2(legacy,native/legacy.name)
with ZipFile(checked(fcl/'libs/NG-GL4ES-release.aar',
        'b2ce8c0e3a45ce89370a49b8b071e151e319152d84b1c68ca2ac4258360cbf7b')) as archive:
    (native/'libng_gl4es.so').write_bytes(archive.read(f'jni/{abi}/libng_gl4es.so'))
