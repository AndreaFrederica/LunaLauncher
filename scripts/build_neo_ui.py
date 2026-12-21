#!/usr/bin/env python3
import shutil
import os
import subprocess
import sys
from pathlib import Path
import re
from build_cargo_sidecar import desktop_cargo_command


def run(command, cwd):
    print("+", " ".join(str(part) for part in command), flush=True)
    env = os.environ.copy()
    env["CI"] = "true"  # Meson custom targets cannot answer pnpm reinstall prompts.
    # Meson's cached VS environment may predate Pixi's Node installation.
    # Keep explicit `node` commands in package scripts on the pinned runtime.
    pixi_bin = Path(sys.executable).parent
    if (pixi_bin / ("node.exe" if sys.platform == "win32" else "node")).is_file():
        env["PATH"] = str(pixi_bin) + os.pathsep + env.get("PATH", "")
    if sys.platform == "win32" and Path(command[0]).suffix.lower() == ".bat":
        # pnpm adds node_modules bins before starting cmd.exe. Leave space
        # for them when Meson's MSVC environment inherits a long user PATH.
        tool_roots = [str(pixi_bin), env.get("SystemRoot", r"C:\Windows")]
        prefixes = [root.rstrip("\\/").casefold() + "\\" for root in tool_roots]
        paths = env["PATH"].split(os.pathsep)
        env["PATH"] = os.pathsep.join(dict.fromkeys(
            path for path in paths if (path.rstrip("\\/").casefold() + "\\").startswith(tuple(prefixes))
        ))
    subprocess.check_call([str(part) for part in command], cwd=cwd, env=env)


def prepare_frontend(pnpm, source, build):
    # Keep the pnpm store in a reusable location so package archives are
    # shared across CI runs and local rebuilds.
    store_dir = Path(os.environ["LUNA_PNPM_STORE_DIR"]).resolve() if os.environ.get("LUNA_PNPM_STORE_DIR") else build / "pnpm-store"
    run([pnpm, "install", "--frozen-lockfile", "--store-dir", store_dir], source)


def sync_frontend(source: Path, build: Path) -> tuple[Path, Path]:
    """Synchronize source files into a persistent, writable staging checkout.

    The source checkout can be protected by a Windows ACL that prevents the
    temporary files created by esbuild from being removed.  A persistent
    staging checkout preserves pnpm's node_modules while still allowing the
    source tree to be refreshed for each Meson invocation.
    """
    stage_root = build / "frontend-stage"
    frontend = stage_root / "neo-ui"
    stage_root.mkdir(parents=True, exist_ok=True)

    ignored = shutil.ignore_patterns(
        "node_modules", "dist", ".quasar", ".melody-preview", "*.temporary.*"
    )
    if frontend.exists():
        for child in frontend.iterdir():
            if child.name == "node_modules":
                continue
            if child.is_dir() and not child.is_symlink():
                shutil.rmtree(child)
            else:
                child.unlink()
    shutil.copytree(source, frontend, ignore=ignored, dirs_exist_ok=True)

    program_info = source.parent / "program_info"
    staged_program_info = stage_root / "program_info"
    if program_info.is_dir():
        shutil.copytree(program_info, staged_program_info, dirs_exist_ok=True)
    return frontend, stage_root


def check_local_vue_components(source: Path) -> None:
    """Reject local Vue tags that are present in a template but not imported.

    Vue's production compiler intentionally leaves an unresolved PascalCase
    tag as a custom element. That makes a missing import compile successfully
    while rendering an empty element at runtime. The source tree has no
    global registration for theme components, so a component file is a useful
    and conservative signal for this class of error.
    """
    vue_files = list((source / "src").rglob("*.vue"))
    component_names = {path.stem for path in vue_files}
    tag_pattern = re.compile(r"<([A-Z][A-Za-z0-9]*)\b")
    import_pattern = re.compile(r"import\s+([A-Za-z_$][\w$]*)\s+from\s+[\"'][^\"']+\.vue")
    local_pattern = re.compile(r"(?:const|let|var)\s+([A-Za-z_$][\w$]*)\s*=")
    errors: list[str] = []
    for path in vue_files:
        text = path.read_text(encoding="utf-8")
        used = {name for name in tag_pattern.findall(text) if name in component_names}
        imported = set(import_pattern.findall(text)) | set(local_pattern.findall(text))
        missing = sorted(used - imported)
        if missing:
            errors.append(f"{path}: {', '.join(missing)}")
    if errors:
        raise SystemExit("Unresolved local Vue components:\n" + "\n".join(errors))


def main():
    pnpm, cargo, source, build, output = map(Path, sys.argv[1:])
    source = source.resolve()
    build = build.resolve()
    check_local_vue_components(source)
    frontend, _stage_root = sync_frontend(source, build)
    prepare_frontend(pnpm, frontend, build)
    # .quasar/tsconfig.json is generated and intentionally excluded from the
    # source sync. Generate it in the staging checkout before strict checking.
    run([pnpm, "exec", "quasar", "prepare"], frontend)
    # Strict template/type diagnostics are build blockers now that the
    # existing warning backlog has been cleared.
    run([pnpm, "typecheck:strict"], frontend)
    run([pnpm, "exec", "quasar", "build"], frontend)
    # Invoke Pixi's Node directly: nested pnpm batch scripts can lose Node's
    # search path after Meson activates the cached Windows compiler environment.
    node = Path(sys.executable).parent / ("node.exe" if sys.platform == "win32" else "node")
    if not node.is_file():
        raise SystemExit("Pinned Node runtime unavailable; run this build through Pixi")
    run([node, "scripts/build-bridge.mjs"], frontend)
    bridge = frontend / "src-tauri/generated/webui-bridge.js"
    if not bridge.is_file() or bridge.stat().st_size < 1024:
        raise SystemExit("Neo UI bridge was not generated by pnpm build")
    cargo_target = (
        Path(os.environ["LUNA_CARGO_TARGET_ROOT"]).resolve() / "neo-ui"
        if os.environ.get("LUNA_CARGO_TARGET_ROOT")
        else build / "cargo-target"
    )
    run(
        desktop_cargo_command(cargo, ["--locked", "--release", "--features", "custom-protocol",
                                     "--target-dir", cargo_target, "--bin", "luna-neo-ui"]),
        frontend / "src-tauri",
    )
    binary = cargo_target / "release" / ("luna-neo-ui.exe" if sys.platform == "win32" else "luna-neo-ui")
    if not binary.is_file():
        raise SystemExit(f"Neo UI build did not produce {binary}")
    output.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(binary, output)


if __name__ == "__main__":
    main()
