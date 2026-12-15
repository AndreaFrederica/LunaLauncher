//! LunaLauncher application adapter.
//!
//! The reusable installation engine lives in [`luna_installer_shell::engine`].
//! This module supplies Luna-specific entry points, instance-layout settings,
//! shortcuts, registry integration, and persisted installer configuration.

use std::path::{Path, PathBuf};

use anyhow::{Context, Result};

use luna_installer_shell::{
    archive, config,
    engine::{self, InstallBackend, InstallRequest},
    platform,
    sfx::PayloadSource,
};

fn current_executable_directory() -> Option<PathBuf> {
    std::env::current_exe()
        .ok()
        .and_then(|path| path.parent().map(Path::to_path_buf))
}

#[derive(Debug, Clone)]
pub(crate) struct LauncherSetup {
    pub(crate) migration: Option<luna_installer_shell::migration::Plan>,
    pub(crate) instance_layout: config::InstanceLayoutMode,
    pub(crate) portable_mode: bool,
    pub(crate) add_to_path: bool,
    pub(crate) data_dir: Option<PathBuf>,
    pub(crate) register_instance_store: bool,
    pub(crate) instance_store_path: Option<PathBuf>,
    pub(crate) instance_store_format: config::InstanceStoreFormat,
}

#[derive(Debug)]
pub(crate) enum InstallMessage {
    Progress { fraction: f32, text: String },
    Finished(Result<usize, String>),
}

struct LunaInstallBackend {
    entry_point: config::EntryPoint,
    desktop_shortcuts: bool,
    start_menu_shortcuts: bool,
    setup: LauncherSetup,
    launch_after: bool,
    launch_monitor: Option<platform::LaunchMonitor>,
    setup_executable: Option<PathBuf>,
}

impl InstallBackend for LunaInstallBackend {
    fn before_install(&self, destination: &Path) -> Result<()> {
        if !self.setup.portable_mode {
            if let Some(path) = &self.setup.data_dir {
                platform::prepare_data_directory(path, destination)?;
            }
        }
        if let Some(plan) = &self.setup.migration { plan.validate()?; }
        Ok(())
    }

    fn after_install(&self, destination: &Path, installed_entries: &[String]) -> Result<()> {
        install_uninstaller_copy(destination)?;
        platform::create_shortcuts(
            destination,
            self.entry_point,
            self.desktop_shortcuts,
            self.start_menu_shortcuts,
        )?;
        platform::configure_shell_shortcuts(destination, self.entry_point, self.start_menu_shortcuts)?;
        if let Some(plan) = &self.setup.migration { plan.apply()?; }
        platform::configure_launcher(
            destination,
            self.setup.portable_mode,
            self.setup.register_instance_store,
            self.setup.instance_store_path.as_deref(),
            self.setup.instance_store_format,
            self.setup.data_dir.as_deref(),
        )?;
        platform::configure_windows_installation(destination, self.setup.portable_mode)?;
        let add_to_path = self.setup.add_to_path && !self.setup.portable_mode;
        platform::configure_user_path(destination, add_to_path)?;
        config::save(&config::InstallConfig {
            install_dir: destination.to_path_buf(),
            installed_entries: installed_entries.to_vec(),
            adjacent_setup: self.setup_executable.as_ref().and_then(|path| {
                let install_dir = destination.canonicalize().ok()?;
                let parent = config::adjacent_setup_directory(&install_dir)?;
                (path.parent()? == parent).then_some(PathBuf::from(path.file_name()?))
            }),
            entry_point: self.entry_point,
            desktop_shortcuts: self.desktop_shortcuts,
            start_menu_shortcuts: self.start_menu_shortcuts,
            add_to_path,
            keep_user_data: true,
            instance_layout: self.setup.instance_layout,
            portable_mode: self.setup.portable_mode,
            data_dir: self.setup.data_dir.clone(),
            register_instance_store: self.setup.register_instance_store,
            instance_store_path: self.setup.instance_store_path.clone(),
            instance_store_format: self.setup.instance_store_format,
        })?;
        if self.launch_after && self.entry_point != config::EntryPoint::Both {
            platform::launch_with_monitor(destination, self.entry_point, self.launch_monitor)?;
        }
        Ok(())
    }
}

struct LunaExtractBackend {
    entry_point: config::EntryPoint,
    desktop_shortcuts: bool,
    start_menu_shortcuts: bool,
    portable_mode: bool,
}

impl InstallBackend for LunaExtractBackend {
    fn before_install(&self, _destination: &Path) -> Result<()> {
        Ok(())
    }

    fn after_install(&self, destination: &Path, _installed_entries: &[String]) -> Result<()> {
        if self.portable_mode {
            platform::configure_launcher(
                destination,
                true,
                false,
                None,
                config::InstanceStoreFormat::Prism,
                None,
            )?;
        }
        platform::create_shortcuts(
            destination,
            self.entry_point,
            self.desktop_shortcuts,
            self.start_menu_shortcuts,
        )?;
        Ok(())
    }
}

/// Extract a Luna package without saving installer state or creating an
/// uninstaller registration. Portable markers and explicitly requested
/// shortcuts are still applied to the extracted launcher tree.
pub(crate) fn extract_only_with_progress(
    source: &PayloadSource,
    destination: &Path,
    entry_point: config::EntryPoint,
    desktop_shortcuts: bool,
    start_menu_shortcuts: bool,
    portable_mode: bool,
    progress: &mut dyn FnMut(f32, &str),
) -> Result<usize> {
    let backend = LunaExtractBackend {
        entry_point,
        desktop_shortcuts,
        start_menu_shortcuts,
        portable_mode,
    };
    engine::install(
        InstallRequest {
            source,
            destination,
            in_place: false,
            preserve_user_data: true,
        },
        &backend,
        progress,
    )
}

pub(crate) fn install(
    source: &PayloadSource,
    destination: &Path,
    entry_point: config::EntryPoint,
    desktop_shortcuts: bool,
    start_menu_shortcuts: bool,
    setup: LauncherSetup,
    launch_after: bool,
) -> Result<usize> {
    let mut no_progress = |_: f32, _: &str| {};
    install_with_progress(
        source,
        destination,
        entry_point,
        desktop_shortcuts,
        start_menu_shortcuts,
        setup,
        launch_after,
        None,
        &mut no_progress,
    )
}

pub(crate) fn install_with_progress(
    source: &PayloadSource,
    destination: &Path,
    entry_point: config::EntryPoint,
    desktop_shortcuts: bool,
    start_menu_shortcuts: bool,
    setup: LauncherSetup,
    launch_after: bool,
    launch_monitor: Option<platform::LaunchMonitor>,
    progress: &mut dyn FnMut(f32, &str),
) -> Result<usize> {
    validate_new_installation(destination)?;
    let desktop_shortcuts = desktop_shortcuts && !setup.portable_mode;
    let start_menu_shortcuts = start_menu_shortcuts && !setup.portable_mode;
    let installed_entries = archive::list(source)?;
    for (_, target) in platform::entry_targets(destination, entry_point) {
        let expected_name = target
            .file_name()
            .context("launcher entry point has no file name")?
            .to_string_lossy();
        if !installed_entries
            .iter()
            .any(|entry| entry == expected_name.as_ref())
        {
            anyhow::bail!("package is missing the selected launcher entry point: {expected_name}");
        }
    }
    let backend = LunaInstallBackend {
        entry_point,
        desktop_shortcuts,
        start_menu_shortcuts,
        setup,
        launch_after,
        launch_monitor,
        setup_executable: source.footer.and_then(|_| {
            let executable = std::env::current_exe().ok()?.canonicalize().ok()?;
            (source.path.canonicalize().ok()? == executable).then_some(executable)
        }),
    };
    engine::install(
        InstallRequest {
            source,
            destination,
            in_place: current_executable_directory().is_some_and(|directory| {
                directory.canonicalize().ok() == destination.canonicalize().ok()
            }),
            preserve_user_data: true,
        },
        &backend,
        progress,
    )
}

pub(crate) fn validate_new_installation(destination: &Path) -> Result<()> {
    validate_new_installation_in(destination, luna_installer_shell::i18n::Language::detect())
}

pub(crate) fn validate_new_installation_in(destination: &Path, language: luna_installer_shell::i18n::Language) -> Result<()> {
    anyhow::ensure!(!destination.as_os_str().is_empty(), luna_installer_shell::i18n::text(language, "install.required"));
    match std::fs::read_dir(destination) {
        Ok(entries) => {
            anyhow::ensure!(entries.count() == 0, luna_installer_shell::i18n::text(language, "install.empty"));
            Ok(())
        }
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => Ok(()),
        Err(error) => Err(error).context("check installation directory"),
    }
}

#[cfg(test)]
mod install_destination_tests {
    use super::*;

    #[test]
    fn new_install_accepts_an_empty_directory_but_not_an_existing_installation() {
        let root = tempfile::tempdir().unwrap();
        let first = root.path().join("first");
        let second = root.path().join("second");
        std::fs::create_dir(&first).unwrap();
        let record = first.join(config::INSTALL_RECORD);
        std::fs::write(&record, b"existing installation").unwrap();
        assert!(validate_new_installation(&first).is_err());
        assert!(validate_new_installation(Path::new("")).is_err());
        assert!(validate_new_installation(&second).is_ok());
        std::fs::create_dir(&second).unwrap();
        assert!(validate_new_installation(&second).is_ok());
        assert_eq!(std::fs::read(record).unwrap(), b"existing installation");
    }
}

fn install_uninstaller_copy(destination: &Path) -> Result<()> {
    let source = std::env::current_exe().context("locate installer shell for uninstall copy")?;
    let target = destination.join(if cfg!(windows) {
        "luna-installer-shell.exe"
    } else {
        "luna-installer-shell"
    });
    if source.canonicalize().ok().as_deref() == target.canonicalize().ok().as_deref() {
        return Ok(());
    }
    PayloadSource::from_path(&source)?.copy_stub_to(&target).with_context(|| {
        format!(
            "copy installer shell to uninstall path: {}",
            target.display()
        )
    })?;
    Ok(())
}
