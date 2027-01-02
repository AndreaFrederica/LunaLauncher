# SPDX-License-Identifier: GPL-3.0-only
"""Cross-publish Luna.Download with the Android NDK and .NET 10 NativeAOT."""
import os
from pathlib import Path
import subprocess
import sys

VERSION = '10.0.16'
ROOT = Path(__file__).resolve().parents[1]


def build(abi, destination):
    arch, triple = {
        'x86_64': ('x64', 'x86_64-linux-android26'),
        'arm64-v8a': ('arm64', 'aarch64-linux-android26'),
    }[abi]
    rid = 'linux-bionic-' + arch
    target = 'microsoft.netcore.app.runtime.nativeaot.' + rid
    host = 'runtime.win-x64.microsoft.dotnet.ilcompiler'
    ndk = Path(os.environ['NDK_HOME'])
    tools = ndk / 'toolchains/llvm/prebuilt/windows-x86_64/bin'
    env = {**os.environ, 'PATH': str(tools) + os.pathsep + os.environ['PATH']}
    work = ROOT / 'android/build' / ('aot-' + arch)
    work.mkdir(parents=True, exist_ok=True)

    def run(*cmd):
        subprocess.run(cmd, check=True, env=env, cwd=ROOT)

    # Windows SDK RID inference otherwise chooses the regular CoreCLR runtime.
    # Keep compiler, runtime and framework at the same servicing version.
    packs = work / 'packs.csproj'
    packs.write_text(f'''<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup><TargetFramework>net10.0</TargetFramework></PropertyGroup>
  <ItemGroup>
    <PackageDownload Include="{target}" Version="[{VERSION}]" />
    <PackageDownload Include="{host}" Version="[{VERSION}]" />
  </ItemGroup>
</Project>
''')
    run('dotnet', 'restore', packs)
    packages = Path(os.environ.get('NUGET_PACKAGES', Path.home() / '.nuget/packages'))
    runtime = packages / target / VERSION
    framework = runtime / 'runtimes' / rid
    shim = work / 'ssl.o'
    run('clang', '--target=' + triple, '-c', '-fPIC', 'android/neo/download_ssl.c', '-o', shim)
    run('dotnet', 'publish', 'libraries/Luna.Download/Luna.Download.csproj', '-r', rid, '-c', 'Release',
        f'-p:CustomAfterMicrosoftCommonTargets={ROOT}/android/neo/LunaDownload.targets',
        f'-p:LunaAndroidShim={shim}', f'-p:IlcSdkPath={framework.as_posix()}/native/',
        f'-p:IlcFrameworkNativePath={framework.as_posix()}/native/',
        f'-p:IlcFrameworkPath={framework.as_posix()}/lib/',
        '-p:DisableUnsupportedError=true', '-p:PublishAotUsingRuntimePack=false',
        f'-p:RuntimePackagePath={runtime.as_posix()}',
        f'-p:IlcHostPackagePath={(packages / host / VERSION).as_posix()}',
        '-p:IlcUseEnvironmentalTools=true', '-p:TargetTriple=' + triple,
        '-p:CppCompilerAndLinker=clang', '-p:StripSymbols=false', '-p:CppCompiler=clang',
        '-p:RuntimeFrameworkVersion=' + VERSION, '-p:IlcOptimizationPreference=Size',
        '-p:IlcSingleThreaded=true', '-o', work)
    destination.mkdir(parents=True, exist_ok=True)
    run('llvm-strip', '--strip-unneeded', work / 'Luna.Download.so', '-o', destination / 'libLuna.Download.so')


if __name__ == '__main__':
    build(sys.argv[1], Path(sys.argv[2]))
