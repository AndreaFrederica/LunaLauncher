project(
  'LunaLauncher',
  ['c', 'cpp', 'java'],
  version: '12.0.0',
  meson_version: '>=1.4.0',
  default_options: [
    'buildtype=release',
    'b_ndebug=if-release',
    'b_vscrt=md',
    'c_std=c11',
    'cpp_std=c++23,c++latest',
    'warning_level=0',
  ],
)

host_system = host_machine.system()
is_windows = host_system == 'windows'
is_linux = host_system == 'linux'
is_macos = host_system == 'darwin'

if is_macos
  add_languages('objcpp', required: true)
  if host_machine.cpu_family() == 'aarch64'
    # Qt 6.10.1 uses __yield() without including its ACLE declaration.
    add_project_arguments('-include', 'arm_acle.h', language: ['cpp', 'objcpp'])
  endif
endif

if not is_windows and not is_linux and not is_macos
  error('This Meson build supports Windows, Linux, and macOS targets.')
endif

if meson.project_source_root() == meson.project_build_root()
  error('In-source Meson builds are not supported.')
endif

qt = import('qt6')
fs = import('fs')
if is_windows
  windows = import('windows')
endif

git_prog = find_program('git', required: false)
python_prog = find_program('python', required: true)

cc = meson.get_compiler('c')
cpp = meson.get_compiler('cpp')

if cpp.get_argument_syntax() == 'msvc'
  add_project_arguments(
    [
      '-DUNICODE',
      '-D_UNICODE',
      '/permissive-',
      '/Zc:__cplusplus',
      '/Zc:preprocessor',
      '/utf-8',
      '/W4',
      '/wd4100',
    ],
    language: 'cpp',
  )
  add_project_link_arguments(['/STACK:8388608'], language: ['c', 'cpp'])
else
  add_project_arguments(
    [
      '-fstack-protector-strong',
      '-DQT_NO_DEBUG',
    ],
    language: ['c', 'cpp'],
  )
endif

add_project_arguments(
  [
    '-DQT_WARN_DEPRECATED_UP_TO=0x060400',
    '-DQT_DISABLE_DEPRECATED_UP_TO=0x060400',
  ],
  language: 'cpp',
)

qt_core_dep = dependency('Qt6Core', method: 'cmake', required: true)
qt_widgets_dep = dependency('Qt6Widgets', method: 'cmake', required: true)
qt_svg_dep = dependency('Qt6Svg', method: 'cmake', required: true)
qt_network_dep = dependency('Qt6Network', method: 'cmake', required: true)
qt_networkauth_dep = dependency('Qt6NetworkAuth', method: 'cmake', required: true)
qt_concurrent_dep = dependency('Qt6Concurrent', method: 'cmake', required: true)
qt_websockets_dep = dependency('Qt6WebSockets', method: 'cmake', required: true)
qt_xml_dep = dependency('Qt6Xml', method: 'cmake', required: true)
qt_gui_dep = dependency('Qt6Gui', method: 'cmake', required: true)
qt_test_dep = dependency('Qt6Test', method: 'cmake', required: true)
qt_opengl_dep = dependency('Qt6OpenGL', method: 'cmake', required: true)
qt_multimedia_dep = dependency('Qt6Multimedia', method: 'cmake', required: true)
qt_dbus_dep = dependency('Qt6DBus', method: 'cmake', required: false)
qt_plugin_dir = run_command(
  python_prog,
  '-c',
  'import os; print(os.environ.get("LUNA_QT_PLUGIN_DIR", ""))',
  check: true,
).stdout().strip()
if qt_plugin_dir == ''
  qtpaths_prog = find_program('qtpaths6', 'qtpaths', required: true)
  qt_plugin_dir = run_command(qtpaths_prog, '--query', 'QT_INSTALL_PLUGINS', check: true).stdout().strip()
endif
if is_windows
  qt_webp_plugin_name = get_option('buildtype') == 'debug' ? 'qwebpd.dll' : 'qwebp.dll'
elif is_macos
  qt_webp_plugin_name = 'libqwebp.dylib'
else
  qt_webp_plugin_name = 'libqwebp.so'
endif
qt_webp_plugin = join_paths(qt_plugin_dir, 'imageformats', qt_webp_plugin_name)
if not fs.exists(qt_webp_plugin)
  error('Qt WebP image plugin was not found: ' + qt_webp_plugin)
endif

if is_windows
  # Qt's Windows OpenSSL builds provide this runtime DLL next to the Qt
  # binaries. Install it with the launcher so QtNetwork can initialize TLS
  # on machines without OpenSSL already installed.
  qt_crypto_candidates = [
    qt_plugin_dir / '..' / 'bin' / 'libcrypto-3-x64.dll',
    qt_plugin_dir / '..' / '..' / '..' / 'bin' / 'libcrypto-3-x64.dll',
  ]
  pixi_crypto_dll = run_command(
    python_prog,
    '-c',
    'from pathlib import Path; import os, shutil, sys; name = "libcrypto-3-x64.dll"; env = Path(sys.executable).parent; candidates = [Path(shutil.which(name))] if shutil.which(name) else []; candidates += [env / "Library" / "bin" / name, env / "bin" / name, Path(os.environ.get("CONDA_PREFIX", "")) / "Library" / "bin" / name]; print(next((str(path) for path in candidates if path.is_file()), ""))',
    check: true,
  ).stdout().strip()
  if pixi_crypto_dll != ''
    qt_crypto_candidates += pixi_crypto_dll
  endif
  qt_crypto_dll = ''
  foreach candidate : qt_crypto_candidates
    if fs.exists(candidate)
      qt_crypto_dll = candidate
      break
    endif
  endforeach
  if qt_crypto_dll == ''
    error('Qt OpenSSL runtime was not found near: ' + qt_plugin_dir)
  endif
endif
if is_windows
  qt_entrypoint_dep = cpp.find_library(
    'Qt6EntryPoint',
    dirs: [meson.project_source_root() / 'third_party/qt/6.10.1/msvc2022_64/lib'],
    required: true,
  )
else
  qt_entrypoint_dep = dependency('', required: false)
endif

zlib_dep = dependency('zlib', fallback: ['zlib', 'zlib_dep'], required: true)
libarchive_dep = dependency('libarchive', fallback: ['libarchive', 'libarchive_dep'], required: true)
libqrencode_dep = dependency('libqrencode', fallback: ['qrencode', 'qrencode_dep'], required: true)
tomlplusplus_dep = dependency('tomlplusplus', fallback: ['tomlplusplus', 'tomlplusplus_dep'], required: true)

threads_dep = dependency('threads', required: false)
dl_dep = dependency('dl', required: false)
math_dep = cc.find_library('m', required: false)
gamemode_dep = dependency('gamemode', required: is_linux ? get_option('gamemode') : false)

launcher_name = 'LunaLauncher'
launcher_common_name = 'LunaLauncher'
launcher_display_name = 'Luna Launcher'
launcher_app_binary_name = 'lunalauncher'
launcher_app_id = 'org.lunalauncher.LunaLauncher'
launcher_svg_file_name = 'org.lunalauncher.LunaLauncher.svg'
launcher_env_name = 'LUNALAUNCHER'
launcher_domain = 'lunalauncher.org'
launcher_config_file = 'lunalauncher.cfg'
launcher_git_url = 'https://github.com/AndreaFrederica/LunaLauncher'
launcher_copyright = '© 2025 Luna Launcher Contributors\\n© 2022-2025 Prism Launcher Contributors\\n© 2021-2022 PolyMC Contributors\\n© 2012-2021 MultiMC Contributors'
build_date = run_command(
  python_prog,
  '-c',
  'import datetime, os; value = os.environ.get("LUNA_BUILD_DATE"); print((datetime.datetime.strptime(value, "%Y%m%d").date() if value else datetime.date.today()).isoformat())',
  check: true,
).stdout().strip()
release_revision = run_command(
  python_prog,
  '-c',
  'import os; print(os.environ.get("LUNA_RELEASE_REVISION", "").strip())',
  check: true,
).stdout().strip()
launcher_version_parts = meson.project_version().split('.')
launcher_version_major = launcher_version_parts[0].to_int()
launcher_version_minor = launcher_version_parts[1].to_int()
launcher_version_patch = launcher_version_parts[2].to_int()
launcher_version_prerelease = build_date.replace('-', '')
if release_revision != ''
  if release_revision.startswith('r') or release_revision.startswith('alpha')
    launcher_version_prerelease += release_revision
  else
    launcher_version_prerelease += 'r' + release_revision
  endif
endif
launcher_version_name = '@0@.@1@.@2@-@3@'.format(launcher_version_major, launcher_version_minor, launcher_version_patch, launcher_version_prerelease)
launcher_version_name4 = '@0@.@1@.@2@.0'.format(launcher_version_major, launcher_version_minor, launcher_version_patch)
launcher_version_name4_comma = '@0@,@1@,@2@,0'.format(launcher_version_major, launcher_version_minor, launcher_version_patch)
launcher_build_platform = '@0@-@1@'.format(host_machine.system(), host_machine.cpu_family())
launcher_updater_github_repo = 'https://github.com/AndreaFrederica/LunaLauncher'
launcher_build_artifact = ''
if host_machine.system() == 'windows'
  launcher_build_artifact = 'windows-' + (host_machine.cpu_family() == 'aarch64' ? 'arm64' : 'x64')
elif is_macos
  launcher_build_artifact = 'macos-' + (host_machine.cpu_family() == 'aarch64' ? 'arm64' : 'x64')
elif is_linux
  launcher_build_artifact = 'linux-' + (host_machine.cpu_family() == 'aarch64' ? 'arm64' : 'x64')
endif
launcher_news_rss_url = 'https://prismlauncher.org/feed/feed.xml'
launcher_news_open_url = 'https://prismlauncher.org/news'
launcher_wiki_url = 'https://prismlauncher.org/wiki/'
launcher_help_url = 'https://prismlauncher.org/wiki/help-pages/%1'
launcher_login_callback_url = 'https://lunalauncher.sirrus.cc/oauth-callback.html'
launcher_legacy_fmllibs_base_url = 'https://files.prismlauncher.org/fmllibs/'
launcher_meta_url = 'https://meta.prismlauncher.org/v1/'
launcher_imgur_client_id = '5b97b0713fba4a3'
launcher_bug_tracker_url = 'https://github.com/AndreaFrederica/LunaLauncher/issues'
launcher_translations_url = 'https://i18n.sirrus.cc/'
launcher_translation_files_url = 'https://i18n.sirrus.cc/'
launcher_matrix_url = 'https://prismlauncher.org/matrix'
launcher_discord_url = 'https://prismlauncher.org/discord'
launcher_subreddit_url = 'https://prismlauncher.org/reddit'
launcher_user_agent = '@0@/@1@'.format(launcher_common_name, launcher_version_name)
if is_windows
  launcher_glfw_library_name = 'glfw.dll'
  launcher_openal_library_name = 'OpenAL.dll'
  launcher_sdl_library_name = 'SDL3.dll'
elif is_macos
  launcher_glfw_library_name = 'libglfw.dylib'
  launcher_openal_library_name = 'libopenal.dylib'
  launcher_sdl_library_name = 'libSDL3.dylib'
else
  launcher_glfw_library_name = 'libglfw.so'
  launcher_openal_library_name = 'libopenal.so'
  launcher_sdl_library_name = 'libSDL3.so'
endif
launcher_msa_client_id = 'a60a8e54-8c3c-4b25-9fe4-8ec4e616c410'
launcher_curseforge_api_key = '$2a$10$wuAJuNZuted3NORVmpgUC.m8sI.pv1tOPKZyBgLFGjxFp/br0lZCC'
launcher_enable_java_downloader = get_option('enable_java_downloader')
launcher_enable_luna_download = get_option('build_luna_download')
launcher_enable_yukari_connect = get_option('build_yukari_connect')
launcher_developer_mode_build = get_option('developer_mode_build')
launcher_bundle_aria2c = get_option('bundle_aria2c')
launcher_aria2c_path = get_option('aria2c_path')

curseforge_webview_opt = get_option('curseforge_webview')
cargo_prog = find_program('cargo', required: curseforge_webview_opt)
launcher_enable_curseforge_webview = cargo_prog.found()
if launcher_enable_curseforge_webview and is_linux
  webkit2gtk_dep = dependency('webkit2gtk-4.1', required: curseforge_webview_opt)
  gtk3_dep = dependency('gtk+-3.0', required: curseforge_webview_opt)
  launcher_enable_curseforge_webview = webkit2gtk_dep.found() and gtk3_dep.found()
endif

git_commit = ''
git_tag = 'GIT-NOTFOUND'
git_refspec = 'refs/heads/stable'
if git_prog.found()
  git_commit_result = run_command(git_prog, 'rev-parse', 'HEAD', check: false)
  if git_commit_result.returncode() == 0
    git_commit = git_commit_result.stdout().strip()
  endif

  git_tag_result = run_command(git_prog, 'describe', '--tags', '--exact-match', check: false)
  if git_tag_result.returncode() == 0
    git_tag = git_tag_result.stdout().strip()
  endif

  git_refspec_result = run_command(git_prog, 'symbolic-ref', 'HEAD', check: false)
  if git_refspec_result.returncode() == 0
    git_refspec = git_refspec_result.stdout().strip()
  elif git_commit != ''
    git_refspec = git_commit.substring(0, 8)
  endif
endif

compiler_name = cpp.get_id()
compiler_version = cpp.version()
compiler_target_system = host_machine.system()
compiler_target_system_version = host_machine.kernel()
compiler_target_processor = host_machine.cpu_family()

if is_linux
  binary_dest_dir = 'bin'
  exresource_dest_dir = join_paths('share', launcher_name, 'resources')
  # LunaDownloadLibrary loads libLuna.Download.so from the executable directory.
  library_dest_dir = 'bin'
  plugin_dest_dir = '.'
  resources_dest_dir = '.'
  jars_dest_dir = 'jars'
  framework_dest_dir = '.'
elif is_macos
  app_bundle_dir = launcher_name + '.app/Contents'
  binary_dest_dir = join_paths(app_bundle_dir, 'MacOS')
  exresource_dest_dir = join_paths(app_bundle_dir, 'Resources')
  library_dest_dir = join_paths(app_bundle_dir, 'MacOS')
  plugin_dest_dir = join_paths(app_bundle_dir, 'MacOS')
  resources_dest_dir = join_paths(app_bundle_dir, 'Resources')
  jars_dest_dir = join_paths(app_bundle_dir, 'MacOS', 'jars')
  framework_dest_dir = join_paths(app_bundle_dir, 'Frameworks')
else
  binary_dest_dir = '.'
  exresource_dest_dir = 'resource'
  library_dest_dir = '.'
  plugin_dest_dir = '.'
  resources_dest_dir = '.'
  jars_dest_dir = 'jars'
  framework_dest_dir = '.'
endif

subdir('program_info')
subdir('buildconfig')
subdir('libraries/cmark')
subdir('libraries')
if launcher_enable_luna_download
  subdir('libraries/Luna.Download')

  # Copy the native library next to the launcher executable in the build tree,
  # so the loader finds it when running from the build directory.
  # (If dotnet is missing, luna_download_lib is a disabler and this target is
  # silently disabled as well.)
  luna_download_deploy = custom_target(
    'luna-download-deploy',
    input: luna_download_lib,
    output: 'luna_download_deploy.stamp',
    command: [
      python_prog,
      '-c',
      'import shutil, sys, pathlib; shutil.copy2(sys.argv[1], sys.argv[2]); pathlib.Path(sys.argv[3]).write_text("ok")',
      '@INPUT@',
      meson.current_build_dir() / 'launcher',
      '@OUTPUT@',
    ],
    build_by_default: true,
  )
endif

subdir('launcher')
if not get_option('yggdrasil').disabled()
  subdir('yggdrasil')
endif

if launcher_enable_curseforge_webview
  subdir('tools/curseforge-webview')
endif

neo_ui_opt = get_option('neo_ui')
if not neo_ui_opt.disabled()
  pnpm_prog = find_program('pnpm', required: neo_ui_opt)
  cargo_prog = find_program('cargo', required: neo_ui_opt)
  if pnpm_prog.found() and cargo_prog.found()
    subdir('neo-ui')
  endif
endif



if launcher_enable_yukari_connect
  yukari_connect_install_dir = (
    is_macos
    ? join_paths(resources_dest_dir, 'tools', 'yukariconnect')
    : join_paths('tools', 'yukariconnect')
  )
  yukari_connect_project = subproject(
    'yukariconnect',
    default_options: ['install_dir=' + yukari_connect_install_dir],
  )
endif

if get_option('build_testing')
  subdir('tests')
endif
