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
# Only SDL clients using Android's Vulkan loader need the desktop surface policy.
egl = egl.replace('return (jlong) maybe_load_vulkan();', """
    if (getenv("LUNA_SDL_VIDEO")) {
        void *surface = dlopen("libluna_vulkan_surface.so", RTLD_NOW | RTLD_LOCAL);
        if (surface) return (jlong)surface;
    }
    return (jlong) maybe_load_vulkan();""")
subprocess.run([bin_dir/'clang.exe', *flags, 'android/neo/vulkan_surface.c', '-lvulkan',
                '-o', native/'libluna_vulkan_surface.so'], check=True)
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
            if group=='lwjgl' and not any(v in path for v in ('3.3.3','3.4.1')): continue
            if group=='jre' and path.startswith('jre/'): continue
            src = (runtime if group=='licenses' else runtime/abi) / path
            data = src.read_bytes()
            if hashlib.sha256(data).hexdigest()!=record['sha256']: raise ValueError(path)
            if group=='lwjgl' and '3.4.1' in path and path.endswith('.so'):
                # Do not overwrite 3.3.3's identically named JNI libraries.
                out.write(src,'lwjgl/native/3.4.1/'+src.name)
            elif group in ('openal','lwjgl') and path.endswith('.so'):
                shutil.copy2(src, native/src.name)
            else:
                if path not in out.NameToInfo: out.write(src,path)
    for required in ('lwjgl/java/3.4.1/lwjgl-sdl.jar', 'lwjgl/native/3.4.1/liblwjgl.so'):
        if required not in out.NameToInfo:
            raise ValueError(f'Missing {required}; regenerate the Android runtime manifest with both LWJGL versions')
    for license_file in Path('android/neo/licenses').glob('*.txt'):
        out.write(license_file, 'licenses/'+license_file.name)
    out.write(am/'LICENSE','licenses/Amethyst-LICENSE')
(assets/'runtime-id').write_text(hashlib.sha256((assets/'luna-runtime.zip').read_bytes()).hexdigest())

# FCL supplies ABI-specific renderer libraries. Pin inputs before staging.
fcl = Path(os.environ['LUNA_FCL_ROOT']) / 'FCL'
def checked(path, digest):
    if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        raise ValueError(f'Unrecognized renderer build: {path}')
    return path
# Minecraft 26.4.1 loads JNA before initializing its renderer. The desktop
# dispatch library in the Mojang jar depends on glibc, unavailable on Android.
jna = checked(fcl/'src/main/assets/app_runtime/jna/5.19.1/natives'/abi/'libjnidispatch.so', {
    'arm64-v8a':'abc26e994517bcaa3309acdb0a27373864086c7569c89d3087b8626fada9ef06',
    'x86_64':'3809247e9b804a05ed8377b87d545cf5b5e97f960f75e725bc8497b40260e417'}[abi])
shutil.copy2(jna, native/jna.name)
legacy = checked(fcl/'src/main/jniLibs'/abi/'libgl4es_114.so', {
    'arm64-v8a':'3dbcc87baae1436f2affb923eda053d7e256f0aa032654452e2b2092566f6b24',
    'x86_64':'eba6fa929bfde45afa60ea92788493ffa5f0ebe635b482452447d0631bd5811f'}[abi])
shutil.copy2(legacy,native/legacy.name)
with ZipFile(checked(fcl/'libs/NG-GL4ES-release.aar',
        'b2ce8c0e3a45ce89370a49b8b071e151e319152d84b1c68ca2ac4258360cbf7b')) as archive:
    (native/'libng_gl4es.so').write_bytes(archive.read(f'jni/{abi}/libng_gl4es.so'))

for archive_name, digest in {
    'SDL-release': '5527d2e59e76b7a58eef0d54bb8ae0ca153593a9dfc0ed73ac84fb829520298b',
    'MobileGlues-release': 'd92070c32c155822ca9d6be200130cbe74b8b8e725eb7bbc9da1a2d3348434b3',
    'SimpleFPEWrapper-release': '2b6e7d24e91786aeda82f219f1c9a2df45f6811eddc86cc568d1011f581454a8',
    'spirv-cross-natives': '7d3614880b8ae3019a21706045743af692d05711394f9cdaea58437bf07eeaee',
    'kopper-zink-release': '274963d49c63592667244f55ec0ccb3d97f3d26f87fe7205729db8acc84dc5ea',
}.items():
    with ZipFile(checked(fcl/'libs'/f'{archive_name}.aar', digest)) as archive:
        for entry in archive.namelist():
            if entry.startswith(f'jni/{abi}/') and entry.endswith('.so'):
                (native/Path(entry).name).write_bytes(archive.read(entry))

for name, hashes in {
    'libEGL_angle.so': {
        'arm64-v8a': 'a34c326b3702bf1d32e9081a6cb2b1e01514b85336f8c3f34bc9a73ee203de51',
        'x86_64': '0b0f113fdd8c20edf164f8d74f2364aa22a304012c1a7ad26ee39e54944d8926'},
    'libGLESv2_angle.so': {
        'arm64-v8a': '0e0d9347086282008752b9bca0f87a8bb912b22129b6374c1a14a8aaf6fad28c',
        'x86_64': 'efbc704ece7ad6dc0733e0bcb07b07210479274428fc9eef3bc1342b2821ee47'},
    'libvgpu.so': {
        'arm64-v8a': '253c2e03f90d775b51f3690bc24b3e0d67304e6e63b65f0f1ac80cda7a9e2689',
        'x86_64': '5f487a44d1e50be884774ca5dd9a2db88eb9b044f19b2caa5ca708c1d64ed7b6'},
}.items():
    shutil.copy2(checked(fcl/'src/main/jniLibs'/abi/name, hashes[abi]), native/name)

subprocess.run([bin_dir/'clang.exe', *flags, 'android/neo/sdl_video.c', '-L'+str(native), '-lSDL3', '-lEGL',
                '-o', native/'libluna_sdl_video.so'], check=True)

# LWJGL 3.4 resolves the full SPIRV-Tools API at class initialization. The
# bundled shaderc retains validation but drops unused version/option exports.
# Link those original NDK translation units alongside the same validator.
spv = Path(os.environ['NDK_HOME']) / 'sources/third_party/shaderc/third_party/spirv-tools'
subprocess.run([sys.executable, spv/'utils/update_build_version.py', spv/'CHANGES', work/'build-version.inc'], check=True)
subprocess.run([bin_dir/'clang++.exe', *flags, '-std=c++17', '-I', spv, '-I', spv/'include',
                '-I', spv/'external/spirv-headers/include', '-I', work,
                spv/'source/software_version.cpp', spv/'source/spirv_reducer_options.cpp',
                spv/'source/spirv_fuzzer_options.cpp', '-L'+str(native), '-Wl,--no-as-needed',
                '-lshaderc', '-o', native/'libluna_spirv_tools.so'], check=True)
