use std::path::{Path, PathBuf};

use anyhow::{Context, Result};
use clap::Parser;
use luna_installer_shell::{archive, config, platform, sfx::PayloadSource};
#[cfg(windows)]
use luna_installer_shell::{update::LocalUpdate, version::LauncherVersion};
#[cfg(windows)]
use update_job::UpdateJob;

mod app;
mod uninstall;
mod ui;
#[cfg(windows)]
mod elevation;
#[cfg(windows)]
mod update_job;
#[cfg(windows)]
mod upgrade_prompt;

use app::{LauncherSetup, install};

#[derive(Debug, Parser)]
#[command(
    name = "luna-installer-shell",
    version,
    about = "LunaLauncher installer and SFX shell"
)]
struct Args {
    /// Use an external ZIP or 7z archive in place of the embedded payload.
    #[arg(long)]
    payload: Option<PathBuf>,
    /// Extract the payload into this directory and exit.
    #[arg(long)]
    extract: Option<PathBuf>,
    /// List payload entries and exit.
    #[arg(long)]
    list: bool,
    /// Install using the saved configuration or the platform default and exit.
    #[arg(long)]
    install: bool,
    /// Add this installation to the current user's PATH.
    #[arg(long, requires = "install", conflicts_with = "no_add_to_path")]
    add_to_path: bool,
    /// Remove this installer's PATH entry.
    #[arg(long, requires = "install")]
    no_add_to_path: bool,
    /// Update or repair an existing installation using this Setup's payload.
    #[arg(long, conflicts_with_all = ["install", "extract", "list", "uninstall", "reset_config"])]
    update: bool,
    /// Run the update worker without a progress window (automation/testing).
    #[arg(long, requires = "update")]
    update_headless: bool,
    /// Require the locally confirmed version to still be newer at install time.
    #[arg(long, requires = "update", hide = true)]
    upgrade_to: Option<String>,
    /// Repair an installation that still matches the specified package version.
    #[arg(long, requires = "update", conflicts_with = "upgrade_to")]
    repair_version: Option<String>,
    /// Existing launcher data directory (for update logs and restart).
    #[arg(long, requires = "update")]
    data_root: Option<PathBuf>,
    /// Restart the UI that requested the update.
    #[arg(long, requires = "update", value_parser = ["classic", "neo", "both"])]
    restart_entry: Option<String>,
    #[arg(long, requires_all = ["update", "install_dir"], conflicts_with = "update_headless", hide = true)]
    elevated_retry: bool,
    /// Override the installation directory or select an existing copy to update.
    #[arg(long, value_name = "DIR")]
    install_dir: Option<PathBuf>,
    /// Do not launch the selected entry point after installation.
    #[arg(long)]
    no_launch: bool,
    /// Reset installer configuration and exit.
    #[arg(long)]
    reset_config: bool,
    /// Uninstall an existing installation and exit.
    #[arg(long, value_name = "DIR")]
    uninstall: Option<PathBuf>,
    /// Remove the user data directory during uninstall.
    #[arg(long, requires = "uninstall")]
    purge: bool,
    #[arg(long, requires = "uninstall")]
    silent: bool,
}

fn main() -> Result<()> {
    let args = Args::parse();
    if args.update {
        let headless = args.update_headless || args.elevated_retry;
        let result = run_requested_update(args);
        if !headless {
            show_unreported_update_error(&result);
        }
        return result;
    }
    if args.reset_config {
        config::reset()?;
        return Ok(());
    }
    if let Some(install_dir) = args.uninstall {
        let target = uninstall::target(&install_dir)?;
        if uninstall::relocate(&target, args.purge, args.silent)? {
            return Ok(());
        }
        return if args.silent {
            uninstall::run(&target, args.purge, &mut |_| {})
        } else {
            ui::run_uninstall(target, args.purge)
        };
    }
    // The shell copied into the installation directory becomes the user's
    // launcher entry point after the first install. Opening that copy again
    // should launch the selected UI directly instead of reopening the wizard.
    if args.payload.is_none()
        && args.extract.is_none()
        && !args.list
        && !args.install
        && args.install_dir.is_none()
        && !args.no_launch
        && let Some(saved) = shell_install_config()?
            .filter(current_executable_is_shell_for_install_dir)
    {
        #[cfg(windows)]
        {
            let source = PayloadSource::from_path(std::env::current_exe()?)?;
            if source.footer.is_some() {
                let result = upgrade_prompt::offer(&source, &saved.install_dir, true, true, None);
                show_unreported_update_error(&result);
                if result? {
                    return Ok(());
                }
            }
        }
        let monitor = platform::current_cursor_monitor();
        if saved.entry_point == config::EntryPoint::Both {
            ui::run_launch_chooser(saved.install_dir, monitor)?;
        } else {
            platform::launch_with_monitor(&saved.install_dir, saved.entry_point, monitor)?;
        }
        return Ok(());
    }
    let source = payload_source(args.payload)?;
    if args.list {
        for name in archive::list(&source)? {
            println!("{name}");
        }
        return Ok(());
    }
    if let Some(destination) = args.extract {
        let count = archive::extract(&source, &destination)?;
        println!("Extracted {count} files to {}", destination.display());
        return Ok(());
    }
    if args.install {
        let mut existing = if args.install_dir.is_none() {
            config::load()?.filter(|saved| !saved.portable_mode)
        } else {
            None
        }.unwrap_or_else(|| config::InstallConfig {
            install_dir: PathBuf::from(default_install_dir()),
            installed_entries: Vec::new(),
            adjacent_setup: None,
            entry_point: config::EntryPoint::Classic,
            desktop_shortcuts: false,
            start_menu_shortcuts: true,
            add_to_path: false,
            keep_user_data: true,
            instance_layout: config::InstanceLayoutMode::Mmc,
            portable_mode: false,
            data_dir: None,
            register_instance_store: false,
            instance_store_path: None,
            instance_store_format: config::InstanceStoreFormat::Prism,
        });
        if let Some(install_dir) = args.install_dir {
            existing.install_dir = install_dir;
        } else if existing.instance_layout == config::InstanceLayoutMode::Vanilla {
            if let Some(install_dir) = vanilla_install_directory() {
                existing.install_dir = install_dir;
            }
        }
        let setup = LauncherSetup {
            migration: None,
            instance_layout: existing.instance_layout,
            portable_mode: existing.portable_mode,
            add_to_path: args.add_to_path || (!args.no_add_to_path && existing.add_to_path),
            data_dir: existing.data_dir,
            register_instance_store: existing.register_instance_store,
            instance_store_path: if existing.instance_layout == config::InstanceLayoutMode::Vanilla
            {
                existing
                    .install_dir
                    .parent()
                    .map(Path::to_path_buf)
                    .or_else(|| existing.instance_store_path.clone())
            } else {
                existing.instance_store_path.clone()
            },
            instance_store_format: existing.instance_store_format,
        };
        let count = install(
            &source,
            &existing.install_dir,
            existing.entry_point,
            existing.desktop_shortcuts,
            existing.start_menu_shortcuts,
            setup,
            !args.no_launch,
        )?;
        println!(
            "Installed {count} files to {}",
            existing.install_dir.display()
        );
        return Ok(());
    }

    ui::run_installer(source, !args.no_launch, args.install_dir)
}

#[cfg(windows)]
fn run_requested_update(args: Args) -> Result<()> {
    let source = payload_source(args.payload)?;
    if args.elevated_retry && !elevation::is_elevated()? {
        anyhow::bail!("the administrator retry must run elevated");
    }
    let standalone = !args.elevated_retry
        && args.restart_entry.is_none()
        && args.upgrade_to.is_none()
        && args.repair_version.is_none();
    let target = if standalone {
        match args.install_dir.as_deref() {
            Some(target) => upgrade_prompt::validate_installation(target)?,
            None if args.update_headless => anyhow::bail!("no existing installation found; pass --install-dir"),
            None => return ui::run_installer(source, !args.no_launch, None),
        }
    } else {
        std::path::absolute(args.install_dir.context("an update worker requires --install-dir")?)?
    };
    let data = if args.elevated_retry {
        args.data_root
    } else {
        args.data_root.or_else(|| luna_installer_shell::update::update_data_root(&target))
    };
    if standalone && !args.update_headless {
        if !upgrade_prompt::offer(&source, &target, false, !args.no_launch, data)? {
            anyhow::bail!("Setup does not contain a launcher package version");
        }
        return Ok(());
    }

    let parse_version = |text| {
        LauncherVersion::parse(text).context("invalid confirmed package version")
    };
    let action = if let Some(text) = args.upgrade_to.as_deref() {
        Some(LocalUpdate::UpgradeTo(parse_version(text)?))
    } else if let Some(text) = args.repair_version.as_deref() {
        Some(LocalUpdate::Repair(parse_version(text)?))
    } else if standalone {
        Some(upgrade_prompt::standalone_action(&source, &target)?)
    } else {
        None
    };
    let entry = args.restart_entry.as_deref().map(|value| match value {
        "neo" => config::EntryPoint::Neo,
        "both" => config::EntryPoint::Both,
        _ => config::EntryPoint::Classic,
    });
    let job = UpdateJob { source, target, data, entry, launch: !args.no_launch, action };
    if args.update_headless || args.elevated_retry {
        job.prepare()?.execute(args.elevated_retry, &mut |_, _| {})
    } else {
        ui::run_update(job)
    }
}

#[cfg(not(windows))]
fn run_requested_update(_: Args) -> Result<()> {
    anyhow::bail!("Setup updates are supported only on Windows")
}

fn show_unreported_update_error<T>(result: &Result<T>) {
    if let Err(error) = result
        && error.downcast_ref::<ui::UpdateFailureShown>().is_none()
    {
        ui::show_error(&format!("{error:#}"));
    }
}

fn shell_install_config() -> Result<Option<config::InstallConfig>> {
    let executable = std::env::current_exe()?;
    if let Some(directory) = executable.parent() {
        if let Some(saved) = config::load_install(directory)? { return Ok(Some(saved)); }
        if let Some(saved) = config::load_install(&directory.join("LunaLauncher"))? { return Ok(Some(saved)); }
    }
    Ok(None)
}

fn current_executable_is_shell_for_install_dir(saved: &config::InstallConfig) -> bool {
    let Ok(executable) = std::env::current_exe() else {
        return false;
    };
    let Some(executable_directory) = executable
        .parent()
        .and_then(|directory| directory.canonicalize().ok())
    else {
        return false;
    };
    let Some(install_directory) = saved.install_dir.canonicalize().ok() else {
        return false;
    };
    if executable_directory == install_directory {
        return executable.file_stem().is_some_and(|name| name.eq_ignore_ascii_case("luna-installer-shell"))
            && (install_directory.join(if cfg!(windows) { "lunalauncher.exe" } else { "lunalauncher" }).is_file()
                || luna_installer_shell::version::recorded_version(&install_directory).is_some());
    }
    // In portable vanilla/HMCL/PCL mode the shell stays in the parent folder
    // while the launcher payload lives in the LunaLauncher subdirectory.
    if config::adjacent_setup_directory(&install_directory) != Some(executable_directory.as_path()) {
        return false;
    }
    if !saved.portable_mode || !saved.adjacent_setup.as_ref().is_some_and(|name| {
        name.as_os_str().eq_ignore_ascii_case(executable.file_name().unwrap_or_default())
    }) {
        return false;
    }
    PayloadSource::from_path(executable)
        .map(|source| source.footer.is_some())
        .unwrap_or(false)
}

fn vanilla_install_directory() -> Option<PathBuf> {
    let executable = std::env::current_exe().ok()?;
    let directory = executable.parent()?.to_path_buf();
    let file_name = executable.file_name()?.to_string_lossy();
    if file_name.eq_ignore_ascii_case("luna-installer-shell.exe")
        || file_name.eq_ignore_ascii_case("luna-installer-shell")
    {
        Some(directory)
    } else {
        Some(directory.join("LunaLauncher"))
    }
}

/// Return the normal per-user launcher installation directory used by the
/// platform installer.  On Windows this mirrors the original NSIS package's
/// `$LOCALAPPDATA\\Programs\\LunaLauncher` default.  It is deliberately
/// separate from the launcher's data/instance directory.
fn default_install_directory() -> PathBuf {
    directories::BaseDirs::new()
        .map(|dirs| {
            let local_data = dirs.data_local_dir();
            if cfg!(windows) {
                local_data.join("Programs").join("LunaLauncher")
            } else {
                local_data.join("LunaLauncher")
            }
        })
        .unwrap_or_else(|| PathBuf::from("LunaLauncher"))
}

fn payload_source(external: Option<PathBuf>) -> Result<PayloadSource> {
    if let Some(path) = external {
        return PayloadSource::from_path(path);
    }
    let executable = std::env::current_exe().context("locate installer executable")?;
    let source = PayloadSource::from_path(executable)?;
    if source.footer.is_none() {
        anyhow::bail!("this executable has no appended SFX payload; pass --payload <zip>");
    }
    Ok(source)
}

fn default_install_dir() -> String {
    default_install_directory().display().to_string()
}

#[cfg(test)]
mod tests {
    use super::default_install_directory;

    #[test]
    fn default_install_directory_is_a_launcher_install_tree() {
        let directory = default_install_directory();
        assert_eq!(
            directory.file_name().and_then(|name| name.to_str()),
            Some("LunaLauncher")
        );
        if cfg!(windows) {
            assert_eq!(
                directory
                    .parent()
                    .and_then(|parent| parent.file_name())
                    .and_then(|name| name.to_str()),
                Some("Programs")
            );
        }
    }
}
