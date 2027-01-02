"""Verify the packaged game runtime and all native ELF targets in a Luna Neo APK."""
from hashlib import sha256
from io import BytesIO
from pathlib import Path
import sys
from zipfile import ZipFile


def verify(apk, abi):
    machine = {'arm64-v8a': 183, 'x86_64': 62}[abi]
    with ZipFile(apk) as package:
        native = {name for name in package.namelist() if name.startswith('lib/') and name.endswith('.so')}
        for lib in ('lunajvm', 'jnidispatch', 'pojavexec', 'gl4es_114', 'ng_gl4es', 'mobileglues', 'SimpleFPEWrapper',
                    'spirv-cross-c-shared', 'vgpu', 'EGL_angle', 'GLESv2_angle', 'EGL_mesa',
                    'glapi', 'glxshim', 'SDL2', 'SDL3', 'zink_dri', 'lwjgl', 'lwjgl_opengl',
                    'lwjgl_stb', 'openal', 'luna_neo_ui_lib', 'luna_yggdrasil', 'luna_sdl_video', 'luna_vulkan_surface', 'shaderc', 'luna_spirv_tools', 'LunaBackend_' + abi):
            if f'lib/{abi}/lib{lib}.so' not in native:
                raise ValueError(f'Missing {lib} for {abi}')
        for name in native:
            if name.split('/')[1] != abi:
                raise ValueError(f'Unexpected ABI: {name}')
            check_elf(package, name, machine)
        source = Path(__file__).resolve().parents[1] / 'android/neo/controls.html'
        packaged = package.read('assets/controls.html').decode('utf8')
        if [line.rstrip() for line in packaged.splitlines()] != source.read_text('utf8').splitlines():
            raise ValueError('Stale game overlay')
        payload = package.read('assets/luna-runtime.zip')
        if sha256(payload).hexdigest() != package.read('assets/runtime-id').decode().strip():
            raise ValueError('Runtime identity mismatch')
        with ZipFile(BytesIO(payload)) as runtime:
            for name in ('lib/libjli.so', 'lib/server/libjvm.so', 'lib/libjava.so', 'lib/libnet.so', 'lib/libnio.so'):
                check_elf(runtime, name, machine)
            for lib in ('liblwjgl.so', 'liblwjgl_opengl.so', 'liblwjgl_stb.so'):
                check_elf(runtime, 'lwjgl/native/3.4.1/'+lib, machine)
            for name in ('lwjgl/java/3.4.1/lwjgl.jar', 'lwjgl/java/3.4.1/lwjgl-sdl.jar',
                         'lwjgl/java/3.4.1/lwjgl-3.4.1-merged-modules.jar', 'lib/modules', 'licenses/Amethyst-LICENSE', 'licenses/GL4ES.txt',
                         'licenses/NG-GL4ES.txt', 'lwjgl/java/3.3.3/lwjgl-3.3.3-merged-modules.jar'):
                if not runtime.getinfo(name).file_size:
                    raise ValueError(f'Empty {name}')
            if not runtime.read('release').startswith(b'IMPLEMENTOR=') or b'JAVA_VERSION="17.' not in runtime.read('release'):
                raise ValueError('Expected Java 17')
    print(f'{apk}: {abi} game runtime verified, {len(native)} native libraries')


def check_elf(package, name, machine):
    with package.open(name) as file:
        header = file.read(32)
    if name.endswith('/libluna_yggdrasil.so'):
        # Android extracts the managed server as a native library, but QProcess
        # needs a position-independent executable with an ELF entry point.
        if int.from_bytes(header[16:18], 'little') != 3 or not int.from_bytes(header[24:32], 'little'):
            raise ValueError(f'Expected executable PIE: {name}')
    if header[:6] != b'\x7fELF\x02\x01' or int.from_bytes(header[18:20], 'little') != machine:
        raise ValueError(f'Unexpected ELF architecture: {name}')


if __name__ == '__main__':
    verify(Path(sys.argv[1]), sys.argv[2])
