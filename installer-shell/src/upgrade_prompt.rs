use std::{
    fs,
    path::{Path, PathBuf},
    process::Command,
};

use anyhow::{Context, Result};
use luna_installer_shell::{
    config,
    i18n::Language,
    platform,
    sfx::PayloadSource,
    update::LocalUpdate,
    version::{package_version, probe_launcher},
};
use rfd::{FileDialog, MessageButtons, MessageDialog, MessageDialogResult, MessageLevel};

use crate::update_job::UpdateJob;

pub(crate) fn find_installation(explicit: Option<&Path>) -> Result<Option<PathBuf>> {
    if let Some(target) = explicit {
        return Ok(Some(
            installation_at(target).context("the selected directory has no lunalauncher.exe")?,
        ));
    }
    let executable = std::env::current_exe()?;
    let folder = executable.parent().context("locate Setup directory")?;
    let candidates = [
        adjacent_installation(folder),
        adjacent_installation(&folder.join("LunaLauncher")),
        config::load().ok().flatten().map(|saved| saved.install_dir),
        platform::registered_install_directory(),
        Some(crate::default_install_directory()),
    ];
    Ok(candidates
        .into_iter()
        .flatten()
        .find_map(|path| installation_at(&path)))
}

fn adjacent_installation(path: &Path) -> Option<PathBuf> {
    [
        config::INSTALL_RECORD,
        "portable.txt",
        ".luna-data-dir",
        ".luna-use-system-data",
        "UserData",
    ]
    .iter()
    .any(|marker| path.join(marker).exists())
    .then(|| path.to_path_buf())
}

fn installation_at(path: &Path) -> Option<PathBuf> {
    let path = path.canonicalize().ok()?;
    (path.parent().is_some() && path.join("lunalauncher.exe").is_file()).then_some(path)
}

pub(crate) fn choose_installation() -> Result<Option<PathBuf>> {
    let title = if Language::detect() == Language::SimplifiedChinese {
        "选择要更新的 LunaLauncher 安装目录"
    } else {
        "Choose the LunaLauncher installation to update"
    };
    match FileDialog::new().set_title(title).pick_folder() {
        Some(path) => find_installation(Some(&path)),
        None => Ok(None),
    }
}

pub(crate) fn standalone_action(source: &PayloadSource, target: &Path) -> Result<LocalUpdate> {
    let available = package_version(source)?.context("Setup does not contain a launcher package version")?;
    let installed = probe_launcher(&target.join("lunalauncher.exe"))?;
    LocalUpdate::for_versions(installed, available)
}

/// Return true if the interaction consumed this invocation. The installed
/// launcher entry may keep launching normally when its own copy is current.
pub(crate) fn offer(
    source: &PayloadSource,
    target: &Path,
    installed_shell: bool,
    launch: bool,
    data: Option<PathBuf>,
) -> Result<bool> {
    let Some(available) = package_version(source)? else {
        return Ok(false);
    };
    let chinese = Language::detect() == Language::SimplifiedChinese;
    let dialog = || {
        MessageDialog::new().set_title(if chinese {
            "LunaLauncher 更新"
        } else {
            "LunaLauncher Update"
        })
    };
    let installed = match probe_launcher(&target.join("lunalauncher.exe")) {
        Ok(version) => version,
        Err(error) if installed_shell => {
            eprintln!("Could not check installed launcher version: {error:#}");
            return Ok(false);
        }
        Err(error) => {
            let description = if chinese {
                format!(
                    "无法识别这个安装的版本。\n{}\n\n{error:#}",
                    target.display()
                )
            } else {
                format!(
                    "Could not read the installed version.\n{}\n\n{error:#}",
                    target.display()
                )
            };
            dialog()
                .set_level(MessageLevel::Error)
                .set_description(description)
                .show();
            return Ok(true);
        }
    };

    if installed_shell && installed >= available {
        return Ok(false);
    }
    let Ok(action) = LocalUpdate::for_versions(installed, available) else {
        let description = if chinese {
            format!(
                "当前版本 {installed} 高于安装包版本 {available}。\n{}",
                target.display()
            )
        } else {
            format!(
                "Installed version {installed} is newer than package version {available}.\n{}",
                target.display()
            )
        };
        dialog().set_description(description).show();
        return Ok(true);
    };

    let repair = matches!(action, LocalUpdate::Repair(_));
    let description = if repair && chinese {
        format!(
            "修复安装 LunaLauncher {available}？\n{}\n\n请先退出该启动器及其游戏。修复会重新安装程序文件，保留实例和设置。",
            target.display()
        )
    } else if repair {
        format!(
            "Repair LunaLauncher {available}?\n{}\n\nClose this launcher and its games first. Repair reinstalls program files and keeps your instances and settings.",
            target.display()
        )
    } else if chinese {
        format!(
            "将 LunaLauncher 从 {installed} 更新到 {available}？\n{}\n\n请先退出该启动器及其游戏。实例和设置会保留。",
            target.display()
        )
    } else {
        format!(
            "Update LunaLauncher from {installed} to {available}?\n{}\n\nClose this launcher and its games first. Your instances and settings will be kept.",
            target.display()
        )
    };
    if dialog()
        .set_description(description)
        .set_buttons(MessageButtons::YesNo)
        .show()
        == MessageDialogResult::Yes
    {
        let target = target.canonicalize()?;
        let data = data.or_else(|| luna_installer_shell::update::update_data_root(&target));
        start_update(UpdateJob {
            source: source.clone(), target, data, entry: None, launch, action: Some(action),
        })?;
    }
    Ok(true)
}

fn start_update(mut job: UpdateJob) -> Result<()> {
    let executable = std::env::current_exe()?.canonicalize()?;
    let source_path = job.source.path.canonicalize()?;
    if !executable.starts_with(&job.target) && !source_path.starts_with(&job.target) {
        return crate::ui::run_update(job, false);
    }

    // A running Setup inside the tree would lock the very directory being
    // replaced. Launch its copy outside the installation and let this process exit.
    let work = tempfile::Builder::new()
        .prefix("luna-local-update-")
        .tempdir()?;
    let worker = work.path().join("luna-installer-shell.exe");
    fs::copy(&executable, &worker)?;
    let payload = if source_path == executable {
        worker.clone()
    } else {
        let file = work.path().join(source_path.file_name().context("payload has no file name")?);
        fs::copy(source_path, &file)?;
        file
    };
    job.source = PayloadSource::from_path(payload)?;
    Command::new(&worker)
        .current_dir(work.path())
        .args(job.worker_args(&worker)?)
        .spawn()
        .context("open update progress window")?;
    let _ = work.keep();
    Ok(())
}
