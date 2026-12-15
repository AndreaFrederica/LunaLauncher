#!/usr/bin/env python3
import filecmp
import os
import platform
import re
import shutil
import subprocess
import sys
from pathlib import Path


QT_VERSION = "6.10.1"
QT_WINDOWS_ARCH = "msvc2022_64"
QT_LINUX_ARCH = "gcc_64"
QT_MACOS_ARCH = "macos"
DEFAULT_MACOS_DEPLOYMENT_TARGET = "13.0"
WINDOWS_PROFILES = {"release", "debug"}
LINUX_CROSS_PROFILE = "linux-x64-gcc-release"
PROFILES = WINDOWS_PROFILES | {LINUX_CROSS_PROFILE}


def repo_root() -> Path:
    return Path(__file__).resolve().parent.parent


def profile_mode(profile: str) -> str:
    validate_profile(profile)
    return "release" if profile == LINUX_CROSS_PROFILE else profile


def profile_system(profile: str) -> str:
    validate_profile(profile)
    if profile == LINUX_CROSS_PROFILE:
        return "linux"
    system = platform.system().lower()
    if system == "windows":
        return "windows"
    if system == "linux":
        return "linux"
    if system == "darwin":
        return "macos"
    raise SystemExit(f"unsupported native platform: {platform.system()}")


def is_cross_profile(profile: str) -> bool:
    validate_profile(profile)
    return profile == LINUX_CROSS_PROFILE


def qt_tools_root(root: Path) -> Path:
    return root / "third_party" / "qt" / QT_VERSION / QT_WINDOWS_ARCH


def qt_target_root(root: Path, profile: str) -> Path:
    system = profile_system(profile)
    if system == "linux":
        arch = QT_LINUX_ARCH
    elif system == "macos":
        arch = QT_MACOS_ARCH
    else:
        arch = QT_WINDOWS_ARCH
    return root / "third_party" / "qt" / QT_VERSION / arch


def qt_config(root: Path, profile: str) -> Path:
    return qt_target_root(root, profile) / "lib" / "cmake" / "Qt6Core" / "Qt6CoreConfig.cmake"


def qt_webp_plugin(root: Path, profile: str) -> Path:
    system = profile_system(profile)
    if system == "windows":
        plugin_name = "qwebpd.dll" if profile_mode(profile) == "debug" else "qwebp.dll"
    elif system == "macos":
        plugin_name = "libqwebp.dylib"
    else:
        plugin_name = "libqwebp.so"
    return qt_target_root(root, profile) / "plugins" / "imageformats" / plugin_name


def webui_enabled() -> bool:
    option = os.environ.get("LUNA_NEO_UI", "disabled").lower()
    if option not in {"enabled", "disabled"}:
        raise SystemExit("LUNA_NEO_UI must be enabled or disabled")
    return option == "enabled"


def build_dir(root: Path, profile: str) -> Path:
    env_override = os.environ.get("LUNA_BUILD_DIR")
    if env_override:
        p = Path(env_override)
        return (p if p.is_absolute() else root / p).resolve()
    variant = "webui-" if webui_enabled() else ""
    return (root / f"build-meson-{variant}{profile}").resolve()


def install_dir(root: Path, profile: str) -> Path:
    env_override = os.environ.get("LUNA_INSTALL_DIR")
    if env_override:
        p = Path(env_override)
        return (p if p.is_absolute() else root / p).resolve()
    variant = "webui-" if webui_enabled() else ""
    return (root / f"install-{variant}{profile}").resolve()


def installed_binary_dir(root: Path, profile: str) -> Path:
    directory = install_dir(root, profile)
    system = profile_system(profile)
    if system == "macos":
        return directory / "LunaLauncher.app" / "Contents" / "MacOS"
    return directory / "bin" if system == "linux" else directory


def task_env(root: Path, profile: str) -> dict[str, str]:
    env = os.environ.copy()
    env.setdefault("CARGO_BUILD_JOBS", "1")
    qt_tools = qt_tools_root(root) if is_cross_profile(profile) else qt_target_root(root, profile)
    qt_target = qt_target_root(root, profile)
    path_entries = [
        entry
        for entry in env.get("PATH", "").split(os.pathsep)
        if "msys64" not in entry.lower()
    ]
    env["PATH"] = os.pathsep.join([str(qt_tools / "bin")] + path_entries)
    # Pixi/MSYS shells may export GCC include and library search paths.  When
    # Meson activates MSVC, those paths are still inherited by `cl` and make
    # it parse MSYS headers as if they were MSVC headers (`__asm__` errors).
    # Keep the normal VS environment, but remove only MSYS entries from the
    # inherited search variables and compiler flags so the Meson action
    # remains reproducible.  The flags matter as much as INCLUDE: a stale
    # `CFLAGS=-ID:/program/msys64/ucrt64/include` is copied into Meson's
    # compiler cache during setup and survives later environment cleanup.
    for variable in ("INCLUDE", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "OBJC_INCLUDE_PATH", "LIB"):
        if variable in env:
            env[variable] = os.pathsep.join(
                entry for entry in env[variable].split(os.pathsep) if "msys64" not in entry.lower()
            )
    for variable in ("CFLAGS", "CXXFLAGS", "CPPFLAGS", "LDFLAGS"):
        if variable in env:
            # Flags are a shell string rather than a path list.  Remove both
            # quoted and unquoted tokens containing an MSYS installation path.
            env[variable] = re.sub(
                r'"[^"\r\n]*msys64[^"\r\n]*"|\S*msys64\S*',
                "",
                env[variable],
                flags=re.IGNORECASE,
            )
            env[variable] = re.sub(r"\s+", " ", env[variable]).strip()
    cmake_prefix_paths = [str(qt_target / "lib" / "cmake")]
    if platform.system().lower() == "linux" and not is_cross_profile(profile) and env.get("CONDA_PREFIX"):
        cmake_prefix_paths.append(env["CONDA_PREFIX"])
    env["CMAKE_PREFIX_PATH"] = os.pathsep.join(cmake_prefix_paths)
    env["LUNA_QT_PLUGIN_DIR"] = str(qt_target / "plugins")
    if platform.system().lower() == "linux" and not is_cross_profile(profile) and env.get("CONDA_PREFIX"):
        # Native desktop SDKs (GTK/WebKit for Tauri) come from the host distro.
        # Keep Pixi first while allowing its pkg-config to see those SDKs.
        multiarch = "aarch64-linux-gnu" if platform.machine() == "aarch64" else "x86_64-linux-gnu"
        env["PKG_CONFIG_PATH"] = os.pathsep.join([
            str(Path(env["CONDA_PREFIX"]) / "lib" / "pkgconfig"),
            str(Path(env["CONDA_PREFIX"]) / "share" / "pkgconfig"),
            f"/usr/lib/{multiarch}/pkgconfig", "/usr/lib/pkgconfig", "/usr/share/pkgconfig",
        ])
        env["PKG_CONFIG_LIBDIR"] = env["PKG_CONFIG_PATH"]
    elif profile_system(profile) == "windows" or is_cross_profile(profile):
        env["PKG_CONFIG_PATH"] = ""
        env["PKG_CONFIG_LIBDIR"] = str(root / ".meson-empty-pkgconfig")
    if profile_system(profile) == "windows":
        env.setdefault("CC", "cl")
        env.setdefault("CXX", "cl")
    else:
        env.pop("CC", None)
        env.pop("CXX", None)
    if profile_system(profile) == "macos":
        env["MACOSX_DEPLOYMENT_TARGET"] = os.environ.get(
            "LUNA_MACOS_DEPLOYMENT_TARGET",
            os.environ.get("MACOSX_DEPLOYMENT_TARGET", DEFAULT_MACOS_DEPLOYMENT_TARGET),
        )
    return env


def run(cmd: list[str], *, cwd: Path, env: dict[str, str] | None = None) -> None:
    print("+", " ".join(cmd), flush=True)
    subprocess.check_call(cmd, cwd=cwd, env=env)


def validate_profile(profile: str) -> None:
    if profile not in PROFILES:
        raise SystemExit(f"unsupported profile: {profile}")


def install_qt_tools(root: Path) -> None:
    if (
        (qt_tools_root(root) / "lib" / "cmake" / "Qt6Core" / "Qt6CoreConfig.cmake").exists()
        and (qt_tools_root(root) / "plugins" / "imageformats" / "qwebp.dll").exists()
        and (qt_tools_root(root) / "plugins" / "imageformats" / "qwebpd.dll").exists()
    ):
        print("Qt build tools already installed")
        return
    run(
        [
            "aqt",
            "install-qt",
            "windows",
            "desktop",
            QT_VERSION,
            "win64_msvc2022_64",
            "-m",
            "qtwebsockets",
            "qtnetworkauth",
            "qtmultimedia",
            "qtimageformats",
            "-O",
            str(root / "third_party" / "qt"),
        ],
        cwd=root,
    )


def install_qt_target(root: Path, profile: str) -> None:
    validate_profile(profile)
    if is_cross_profile(profile):
        install_qt_tools(root)
    if qt_config(root, profile).exists() and qt_webp_plugin(root, profile).exists():
        print("Qt target already installed")
        return
    if profile_system(profile) == "windows":
        install_qt_tools(root)
        return
    if profile_system(profile) == "macos":
        run(
            [
                "aqt",
                "install-qt",
                "mac",
                "desktop",
                QT_VERSION,
                "clang_64",
                "-m",
                "qtwebsockets",
                "qtnetworkauth",
                "qtmultimedia",
                "qtimageformats",
                "-O",
                str(root / "third_party" / "qt"),
            ],
            cwd=root,
        )
        return
    run(
        [
            "aqt",
            "install-qt",
            "linux",
            "desktop",
            QT_VERSION,
            "linux_gcc_64",
            "-m",
            "qtwebsockets",
            "qtnetworkauth",
            "qtmultimedia",
            "qtimageformats",
            "-O",
            str(root / "third_party" / "qt"),
        ],
        cwd=root,
    )


def patch_macos_qt_cmake_configs(root: Path, profile: str) -> None:
    if profile_system(profile) != "macos":
        return

    cmake_root = qt_target_root(root, profile) / "lib" / "cmake"
    property_pattern = re.compile(r'(INTERFACE_INCLUDE_DIRECTORIES\s+")([^"]*)(")')
    patched_files = 0

    for target_file in sorted(cmake_root.glob("Qt6*/Qt6*Targets.cmake")):
        original = target_file.read_text(encoding="utf-8")

        def remove_framework_roots(match: re.Match[str]) -> str:
            paths = match.group(2).split(";")
            framework_roots = [path for path in paths if path.rstrip("/").endswith(".framework")]
            if not framework_roots:
                return match.group(0)

            for framework_root in framework_roots:
                header_prefix = framework_root.rstrip("/") + "/"
                if not any(path.startswith(header_prefix) and path.endswith("Headers") for path in paths):
                    raise SystemExit(
                        f"Refusing to patch unexpected Qt framework include metadata in {target_file}: "
                        f"{framework_root} has no matching Headers entry"
                    )

            filtered = [path for path in paths if path not in framework_roots]
            return match.group(1) + ";".join(filtered) + match.group(3)

        updated = property_pattern.sub(remove_framework_roots, original)
        if updated != original:
            target_file.write_text(updated, encoding="utf-8")
            patched_files += 1

    print(f"Patched Qt framework include metadata in {patched_files} CMake target file(s)")


def configure(root: Path, profile: str) -> None:
    validate_profile(profile)
    if webui_enabled() and is_cross_profile(profile):
        raise SystemExit("Neo UI currently requires a native debug/release build; cross-compilation is not configured")
    install_qt_target(root, profile)
    patch_macos_qt_cmake_configs(root, profile)
    (root / ".meson-empty-pkgconfig").mkdir(exist_ok=True)

    mode = profile_mode(profile)
    system = profile_system(profile)
    bdir = build_dir(root, profile)
    idir = install_dir(root, profile)

    build_testing = os.environ.get("LUNA_BUILD_TESTING", "false").lower() in ("1", "true", "yes")
    build_updater = os.environ.get("LUNA_BUILD_UPDATER", "false" if system == "macos" else "true").lower() in ("1", "true", "yes")
    developer_mode = os.environ.get("LUNA_DEVELOPER_MODE_BUILD", "false").lower() in ("1", "true", "yes")
    use_pch = os.environ.get("LUNA_USE_PCH", "false").lower() in ("1", "true", "yes")

    args = [
        "meson",
        "setup",
        str(bdir),
        "--prefix",
        str(idir),
        "--buildtype",
        mode,
        "-Ddefault_library=static" if mode == "release" else "-Ddefault_library=shared",
        "-Dwarning_level=0",
        f"-Dbuild_testing={'true' if build_testing else 'false'}",
        f"-Ddeveloper_mode_build={'true' if developer_mode else 'false'}",
        f"-Dbuild_updater={'true' if build_updater else 'false'}",
        f"-Duse_pch={'true' if use_pch else 'false'}",
        "-Dbackend_max_links=1",
        f"-Dneo_ui={'enabled' if webui_enabled() else 'disabled'}",
        # Ship the launcher-managed Rust authentication/cache service in every
        # native Pixi build. The Linux cross profile builds a foreign target
        # with the host toolchain, so the native sidecar is disabled there.
        f"-Dyggdrasil={'disabled' if is_cross_profile(profile) else 'enabled'}",
        "-Dbuild_filelinker=true" if system == "windows" else "-Dbuild_filelinker=false",
        "-Dlibarchive:tests=disabled",
        "-Dlibarchive:zlib=enabled",
        "-Dlibarchive:bz2lib=enabled",
        "-Dlibarchive:lz4=enabled",
        "-Dlibarchive:zstd=enabled",
        "-Dlibarchive:lzma=enabled",
        "-Dlibarchive:iconv=disabled",
        "-Dlibarchive:xml2=disabled",
        "-Dlibarchive:expat=disabled",
        "--wrap-mode=forcefallback",
    ]
    if system == "windows":
        args += ["--vsenv", "-Db_vscrt=md"]
    elif is_cross_profile(profile):
        args += ["--cross-file", str(root / "meson" / "cross" / "linux-x64-gcc.ini")]
    if (bdir / "build.ninja").exists():
        args.append("--reconfigure")
    args.append(str(root))
    run(args, cwd=root, env=task_env(root, profile))


def build(root: Path, profile: str, targets: list[str] | None = None) -> None:
    validate_profile(profile)
    jobs = os.environ.get("LUNA_BUILD_JOBS", "4")
    if not jobs.isdecimal() or int(jobs) < 1:
        raise SystemExit("LUNA_BUILD_JOBS must be a positive integer")
    run(["meson", "compile", "-C", str(build_dir(root, profile)), "-j", jobs, *(targets or [])], cwd=root, env=task_env(root, profile))


def prepare_dev_backend(root: Path, profile: str) -> None:
    bdir = build_dir(root, profile)
    if not (bdir / "build.ninja").is_file():
        configure(root, profile)
    windows = profile_system(profile) == "windows"
    target = "lunalauncher-cli" if windows else "lunalauncher"
    binary = target + ".exe" if windows else target
    build(root, profile, [target])
    built = bdir / "launcher" / binary
    installed = installed_binary_dir(root, profile) / binary
    # An interrupted deployment can leave the CLI in place before its runtime.
    pending = bdir / ".dev-backend-deploy-pending"
    if not pending.exists() and installed.is_file() and filecmp.cmp(built, installed, shallow=False):
        print(f"Backend is current: {installed}", flush=True)
        return
    pending.touch()
    build(root, profile)
    install(root, profile)
    pending.unlink()
    print(f"Updated development backend: {installed}", flush=True)


def test_build(root: Path, profile: str) -> None:
    validate_profile(profile)
    system = profile_system(profile)
    bdir = build_dir(root, profile)
    exe_name = "lunalauncher.exe" if system == "windows" else "lunalauncher"
    exe = bdir / "launcher" / exe_name
    if not exe.exists():
        raise SystemExit(f"Build executable not found: {exe}")
    run([str(exe)], cwd=bdir, env=task_env(root, profile))


def test_install(root: Path, profile: str) -> None:
    validate_profile(profile)
    system = profile_system(profile)
    idir = install_dir(root, profile)
    if system == "windows":
        exe = idir / "lunalauncher.exe"
    elif system == "macos":
        exe = idir / "LunaLauncher.app" / "Contents" / "MacOS" / "lunalauncher"
    else:
        exe = idir / "bin" / "lunalauncher"
    if not exe.exists():
        raise SystemExit(f"Installed executable not found: {exe}")
    run([str(exe)], cwd=idir, env=task_env(root, profile))


def clean(root: Path, profile: str) -> None:
    validate_profile(profile)
    bdir = build_dir(root, profile)
    if bdir.exists():
        shutil.rmtree(bdir)
        print(f"Removed {bdir}")


def clean_all(root: Path) -> None:
    for d in root.iterdir():
        if d.is_dir() and (d.name.startswith("build-meson-") or d.name.startswith("install-")):
            shutil.rmtree(d)
            print(f"Removed {d}")


def copy_runtime_dlls(root: Path, profile: str) -> None:
    """Copy Qt modules that are part of the launcher runtime contract.

    ``windeployqt`` discovers DLLs by walking imports from an executable.  The
    launcher keeps the WebSockets and Multimedia dependencies available at the
    Meson level, but some build configurations do not leave a direct import
    for both modules in every installed executable.  Keep these modules in the
    deployed layout explicitly so the runtime is stable across those builds.
    """
    if profile_system(profile) != "windows":
        return

    qt_bin = qt_target_root(root, profile) / "bin"
    install_root = install_dir(root, profile)
    suffix = "d" if profile_mode(profile) == "debug" else ""

    for module in ("Qt6WebSockets", "Qt6Multimedia"):
        source = qt_bin / f"{module}{suffix}.dll"
        if not source.exists():
            raise SystemExit(f"missing Qt runtime DLL: {source}")
        destination = install_root / source.name
        shutil.copy2(source, destination)
        print(f"Copied {source.name} to {destination}")

    # tomlplusplus is built as a shared fallback dependency in debug builds,
    # but its Meson subproject does not install the runtime DLL.  Keep the
    # installed launcher self-contained so it can be started outside the
    # build environment.
    toml_candidates = sorted(
        build_dir(root, profile).glob("subprojects/tomlplusplus-*/src/tomlplusplus-3.dll")
    )
    if toml_candidates:
        source = toml_candidates[0]
        destination = install_root / source.name
        shutil.copy2(source, destination)
        print(f"Copied {source.name} to {destination}")

    # Meson installs fallback shared libraries below ``bin`` while the
    # launcher executables live at the install prefix root. Windows resolves
    # DLLs beside the executable, so mirror the runtime DLLs there for a
    # self-contained external deployment.
    for source in sorted((install_root / "bin").glob("*.dll")):
        destination = install_root / source.name
        shutil.copy2(source, destination)
        print(f"Copied runtime {source.name} to {destination}")


def deploy(root: Path, profile: str) -> None:
    validate_profile(profile)
    system = profile_system(profile)
    if system == "macos":
        idir = install_dir(root, profile)
        app_bundle = idir / "LunaLauncher.app"
        macdeployqt = qt_target_root(root, profile) / "bin" / "macdeployqt"
        if not app_bundle.is_dir():
            raise SystemExit(f"missing macOS app bundle: {app_bundle}")
        if not macdeployqt.exists():
            raise SystemExit(f"missing macdeployqt: {macdeployqt}")
        run(
            [str(macdeployqt), str(app_bundle), "-always-overwrite", "-verbose=2"],
            cwd=idir,
            env=task_env(root, profile),
        )
        return
    if system != "windows":
        print(f"No deploy step for {profile}")
        return
    mode = profile_mode(profile)
    idir = install_dir(root, profile)
    env = task_env(root, profile)
    windeployqt = qt_tools_root(root) / "bin" / "windeployqt.exe"
    if not windeployqt.exists():
        raise SystemExit(f"missing windeployqt: {windeployqt}")

    for exe_name in ["lunalauncher.exe", "lunalauncher-cli.exe", "lunalauncher_filelink.exe", "lunalauncher_updater.exe"]:
        exe = idir / exe_name
        if not exe.exists():
            continue
        run(
            [
                # Reuse Meson's configured VS environment, just as compilation
                # does. A plain Pixi shell otherwise lacks VCINSTALLDIR and
                # windeployqt can omit the compiler runtime on fresh installs.
                "meson", "devenv", "-C", str(build_dir(root, profile)),
                str(windeployqt),
                f"--{mode}",
                "--no-opengl-sw",
                "--no-quick-import",
                "--no-system-d3d-compiler",
                "--no-system-dxc-compiler",
                "--include-plugins",
                "qoffscreen",
                str(exe),
            ],
            cwd=idir,
            env=env,
        )
    copy_runtime_dlls(root, profile)
    if mode == "release":
        build_qt_fonts(root, profile)
        shutil.copy2(root / ".cache/qtfont/build/bin/Qt6Gui.dll", idir / "Qt6Gui.dll")


def build_qt_fonts(root: Path, profile: str, *args: str) -> None:
    if profile_system(profile) != "windows" or profile != "release":
        raise SystemExit("The Qt font patch requires Windows release")
    if not (build_dir(root, profile) / "build.ninja").exists():
        configure(root, profile)
    run(["meson", "devenv", "-C", str(build_dir(root, profile)), "--workdir", str(root),
         sys.executable, str(root / "scripts/qt_font_patch.py"), *args], cwd=root, env=task_env(root, profile))


def install(root: Path, profile: str) -> None:
    validate_profile(profile)
    # Install in place: users may keep external Web UIs and portable data here.
    # Meson overwrites installed artifacts without removing unmanaged files.
    run(["meson", "install", "-C", str(build_dir(root, profile)), "--no-rebuild"], cwd=root, env=task_env(root, profile))
    deploy(root, profile)


def main() -> None:
    if len(sys.argv) < 2:
        raise SystemExit("usage: pixi_meson.py <install-qt|configure|build|install|deploy|test|test-install|clean|clean-all> [profile]")

    root = repo_root()
    command = sys.argv[1]
    profile = sys.argv[2] if len(sys.argv) > 2 else "release"

    if command == "install-qt":
        install_qt_target(root, profile)
    elif command == "configure":
        configure(root, profile)
    elif command == "build":
        build(root, profile, sys.argv[3:])
    elif command == "install":
        install(root, profile)
    elif command == "qt-fonts":
        build_qt_fonts(root, profile, *sys.argv[3:])
    elif command == "deploy":
        deploy(root, profile)
    elif command == "dev-backend":
        prepare_dev_backend(root, profile)
    elif command == "test":
        test_build(root, profile)
    elif command == "test-install":
        test_install(root, profile)
    elif command == "clean":
        clean(root, profile)
    elif command == "clean-all":
        clean_all(root)
    else:
        raise SystemExit(f"unknown command: {command}")


if __name__ == "__main__":
    main()
