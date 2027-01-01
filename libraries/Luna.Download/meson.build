# Luna.Download - .NET download module
# Requires: .NET 10.0+ SDK (dotnet CLI)
#
# Compiles the C# project via NativeAOT into a native shared library:
#   Windows: Luna.Download.dll
#   Linux:   libLuna.Download.so
#   macOS:   libLuna.Download.dylib
# The launcher loads it at runtime through LunaDownloadLibrary (QLibrary).

dotnet_prog = find_program('dotnet', required: false)

if not dotnet_prog.found()
  warning('dotnet SDK not found. Luna.Download will not be built.')
  luna_download_lib = disabler()
else
  # Determine the .NET Runtime Identifier (RID) for the host machine
  if is_windows
    if host_machine.cpu_family() == 'x86_64'
      dotnet_rid = 'win-x64'
    elif host_machine.cpu_family() == 'aarch64'
      dotnet_rid = 'win-arm64'
    else
      dotnet_rid = 'win-x86'
    endif
    luna_download_target_name = 'Luna.Download'
    luna_download_lib_name = 'Luna.Download.dll'
  elif is_linux
    if host_machine.cpu_family() == 'x86_64'
      dotnet_rid = 'linux-x64'
    elif host_machine.cpu_family() == 'aarch64'
      dotnet_rid = 'linux-arm64'
    elif host_machine.cpu_family() == 'arm'
      dotnet_rid = 'linux-arm'
    else
      error('Unsupported Linux architecture for Luna.Download: ' + host_machine.cpu_family())
    endif
    luna_download_target_name = 'libLuna.Download'
    luna_download_lib_name = 'libLuna.Download.so'
  else
    # macOS
    if host_machine.cpu_family() == 'x86_64'
      dotnet_rid = 'osx-x64'
    else
      dotnet_rid = 'osx-arm64'
    endif
    luna_download_target_name = 'libLuna.Download'
    luna_download_lib_name = 'libLuna.Download.dylib'
  endif

  # Map meson buildtype to .NET configuration
  meson_buildtype = get_option('buildtype')
  if meson_buildtype == 'debug'
    dotnet_config = 'Debug'
  else
    dotnet_config = 'Release'
  endif

  luna_download_source_root = meson.current_source_dir()

  # Collect all source files for dependency tracking
  luna_download_sources = run_command(
    python_prog,
    '-c',
    'import os, sys\n'
    + 'root = sys.argv[1]\n'
    + 'for path, dirs, names in os.walk(root):\n'
    + '    dirs[:] = sorted(d for d in dirs if d not in {"bin", "obj", "publish-aot"})\n'
    + '    for name in sorted(names):\n'
    + '        if name.endswith((".cs", ".csproj")):\n'
    + '            print(os.path.relpath(os.path.join(path, name), root))\n',
    luna_download_source_root,
    check: true,
  ).stdout().strip().split('\n')

  # NativeAOT publish: builds or restores from LUNA_DOTNET_CACHE_DIR and writes
  # the shared library directly into the current build dir.
  luna_download_lib = custom_target(
    'Luna.Download',
    input: luna_download_sources,
    depend_files: files('../../scripts/build_luna_download.py'),
    output: luna_download_lib_name,
    command: [
      python_prog,
      meson.project_source_root() / 'scripts' / 'build_luna_download.py',
      dotnet_prog,
      luna_download_source_root,
      dotnet_config,
      dotnet_rid,
      luna_download_target_name,
      '@OUTPUT@',
    ],
    install: true,
    install_dir: library_dest_dir,
    console: true,
  )

  # Convenience target for manual rebuilds
  run_target(
    'luna-download-rebuild',
    command: [
      dotnet_prog,
      'publish',
      luna_download_source_root / 'Luna.Download.csproj',
      '-c', dotnet_config,
      '-r', dotnet_rid,
      '--self-contained', 'true',
      '-p:LunaNativeName=' + luna_download_target_name,
      '-o', meson.current_build_dir(),
      '--nologo',
    ],
  )
endif
