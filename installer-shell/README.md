# LunaLauncher Installer Shell

This is a standalone Rust/CPUI installer and SFX reader for LunaLauncher.
It intentionally does not link to the Qt launcher or depend on the main
repository's C++ build. The shell can be built, tested, and used with an
external ZIP payload before it is assembled into a signed SFX executable.

The project is licensed under the Mozilla Public License 2.0. The launcher
payload remains under its own licenses, including GPLv3 for LunaLauncher.

## Development commands

```text
cargo run -- --payload path/to/app.zip --list
cargo run -- --payload path/to/app.zip --extract path/to/output
cargo run -- --payload path/to/app.zip --install
cargo run -- --payload path/to/app.zip --install --install-dir path/to/target --no-launch
cargo run -- --uninstall path/to/installation
cargo run -- --payload path/to/app.zip
```

From the repository root, use `pixi run package-sfx release` for the Classic
UI tree or `pixi run package-sfx-webui release` for the tree that also includes
NeoUI. Each task writes a ZIP, a self-extracting `-Setup.exe`, and matching
SHA-256 files to `release-assets/`.

Interactive Setup uses CPU-rendered CPUI windows for discovery, installation,
folder selection, archive browsing, extraction, update confirmation and errors.
Windows owns the UAC consent prompt. Choosing a new installation requires an
empty directory. Selecting an existing installation opens update or repair.

Setup detects the Windows UI language and offers English and Simplified Chinese.
Set `LUNA_SETUP_LANGUAGE=en` or `LUNA_SETUP_LANGUAGE=zh` to override detection.
The in-window selection follows the update through its child processes. Setup
keeps its paired translations in `src/i18n.rs`, independent of launcher resources.
Diagnostic details may contain original operating system or engine messages.

The normal MMC/Prism installation location follows the existing Windows
installer convention: `%LOCALAPPDATA%\\Programs\\LunaLauncher`. This launcher
installation directory is independent from the Prism data and instance
directories. Switching back to MMC/Prism restores this installation default;
the original shell directory is only used by the explicit vanilla/HMCL/PCL
portable mode.

On Windows, MMC/Prism mode also installs the per-user integration provided by
the original NSIS package: uninstall metadata, `curseforge:` and
`lunalauncher:` URL handlers, `.mrpack`/`.zip` open-with entries, and the
registered application capabilities. The copied `luna-installer-shell.exe`
is the uninstaller. It removes only manifest-owned program files, keeps unknown
files and data by default, and exposes an explicit second confirmation before
purging a portable installation's `UserData`. It runs outside the installation
when invoked from the copied shell. QuietUninstallString selects silent mode.

The install wizard also configures the launcher's existing data conventions:
MMC mode selects non-portable data and leaves the current directory
unregistered; 原版/HMCL/PCL mode keeps the shell in the current directory,
installs the launcher payload into a `LunaLauncher/` child directory, enables
portable data, and registers that child as a vanilla-compatible store; 自定义
mode exposes the portable checkbox, store path, format, and registration
toggle. Reopening the package shell from either location starts the saved UI
selection directly after installation.

Release ZIP creation omits the portable/system marker files because they are
machine-local installation state rather than launcher payload files.

The SFX assembler places a fixed footer before the ZIP payload. This keeps the
archive readable by standard tools without a trailing private-data warning,
while the shell can still verify the payload hash before extraction.

The install directory contains a small standalone shell stub, not a duplicate of
the full Setup payload. Updates copy and hash-verify affected program files to a
sibling backup before activating them individually; they do not rename the live
installation tree. The sibling backup remains available for manual recovery.
