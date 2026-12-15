use std::{
    fs,
    path::{Path, PathBuf},
    process::Command,
};

use anyhow::{Context, Result};
use luna_installer_shell::{
    config::{self, InstanceLayoutMode},
    i18n::Language,
    platform,
    sfx::PayloadSource,
    update::LocalUpdate,
    version::{package_version, version_before_repair, recorded_version},
};

use crate::update_job::UpdateJob;

pub(crate) fn validate_installation(path: &Path) -> Result<PathBuf> {
    let path = path
        .canonicalize()
        .context("locate the selected installation")?;
    if path.parent().is_none() || (!path.join("lunalauncher.exe").is_file() && recorded_version(&path).is_none()) {
        anyhow::bail!("the selected directory has no lunalauncher.exe");
    }
    Ok(path)
}

pub(crate) struct Installation {
    pub path: PathBuf,
    pub layout: Option<InstanceLayoutMode>,
    pub portable: bool,
}

pub(crate) fn discover_installations() -> Vec<Installation> {
    let registered = platform::registered_install_directory();
    let saved = config::load().ok().flatten();
    let executable = std::env::current_exe().ok();
    let adjacent = executable.as_deref().and_then(Path::parent);
    collect_installations(
        registered
            .into_iter()
            .map(|path| (path, Some(InstanceLayoutMode::Mmc), false))
            .chain(saved.into_iter().map(|record| {
                (
                    record.install_dir,
                    Some(record.instance_layout),
                    record.portable_mode,
                )
            }))
            .chain(std::iter::once((
                crate::default_install_directory(),
                Some(InstanceLayoutMode::Mmc),
                false,
            )))
            .chain(
                adjacent
                    .into_iter()
                    .flat_map(|dir| [dir.to_path_buf(), dir.join("LunaLauncher")])
                    .filter(|dir| {
                        dir.join(config::INSTALL_RECORD).is_file()
                            || dir.join("portable.txt").is_file()
                    })
                    .map(|path| (path, None, false)),
            ),
    )
}

fn collect_installations(
    candidates: impl IntoIterator<Item = (PathBuf, Option<InstanceLayoutMode>, bool)>,
) -> Vec<Installation> {
    let mut installs: Vec<Installation> = Vec::new();
    for (candidate, layout_hint, portable_hint) in candidates {
        let Ok(path) = validate_installation(&candidate) else {
            continue;
        };
        if installs.iter().any(|install| install.path == path) {
            continue;
        }
        let record = config::load_install(&path).ok().flatten();
        let layout = record
            .as_ref()
            .map(|record| record.instance_layout)
            .or(layout_hint);
        let portable = record.as_ref().is_some_and(|record| record.portable_mode)
            || path.join("portable.txt").is_file()
            || (record.is_none() && portable_hint);
        installs.push(Installation {
            path,
            layout,
            portable,
        });
    }
    installs
}

#[cfg(test)]
mod discovery_tests {
    use super::*;

    #[test]
    fn discovery_skips_stale_paths_and_deduplicates_without_losing_local_layout() {
        let root = tempfile::tempdir().unwrap();
        let mmc = root.path().join("MMC");
        let portable = root.path().join("Portable");
        for path in [&mmc, &portable] {
            fs::create_dir(path).unwrap();
            fs::write(path.join("lunalauncher.exe"), []).unwrap();
        }
        fs::write(
            portable.join(config::INSTALL_RECORD),
            r#"{"install_dir":"old location","instance_layout":"vanilla","portable_mode":true}"#,
        )
        .unwrap();
        let installs = collect_installations([
            (
                root.path().join("stale"),
                Some(InstanceLayoutMode::Mmc),
                false,
            ),
            (mmc.clone(), Some(InstanceLayoutMode::Mmc), false),
            (mmc.join("."), None, false),
            (portable.clone(), Some(InstanceLayoutMode::Mmc), false),
        ]);
        assert_eq!(installs.len(), 2);
        assert_eq!(installs[0].path, mmc.canonicalize().unwrap());
        assert!(!installs[0].portable);
        assert_eq!(installs[1].path, portable.canonicalize().unwrap());
        assert_eq!(installs[1].layout, Some(InstanceLayoutMode::Vanilla));
        assert!(installs[1].portable);
    }
}

pub(crate) fn standalone_action(source: &PayloadSource, target: &Path) -> Result<LocalUpdate> {
    let available =
        package_version(source)?.context("Setup does not contain a launcher package version")?;
    let installed = version_before_repair(target)?;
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
    let Some(offer) = check(source, target, installed_shell, launch, data)? else {
        return Ok(false);
    };
    crate::ui::confirm_and_start(offer)?;
    Ok(true)
}

pub(crate) struct Offer {
    pub job: UpdateJob,
    pub versions: String,
    pub repair: bool,
}

pub(crate) fn check(
    source: &PayloadSource,
    target: &Path,
    installed_shell: bool,
    launch: bool,
    data: Option<PathBuf>,
) -> Result<Option<Offer>> {
    let Some(available) = package_version(source)? else {
        return Ok(None);
    };
    let installed = match version_before_repair(target) {
        Ok(version) => version,
        Err(_) if installed_shell => return Ok(None),
        Err(error) => return Err(error.context("Could not read the installed version")),
    };
    if installed_shell && installed >= available {
        return Ok(None);
    }
    let action = LocalUpdate::for_versions(installed, available)?;
    let repair = matches!(action, LocalUpdate::Repair(_));
    let target = target.canonicalize()?;
    let data = data.or_else(|| luna_installer_shell::update::update_data_root(&target));
    let job = UpdateJob {
        source: source.clone(),
        target: target.clone(),
        data,
        entry: None,
        launch,
        action: Some(action),
    };
    Ok(Some(Offer {
        job,
        repair,
        versions: if repair {
            available.to_string()
        } else {
            format!("{installed} → {available}")
        },
    }))
}

pub(crate) fn prepare_update(mut job: UpdateJob, language: Language) -> Result<Option<UpdateJob>> {
    let executable = std::env::current_exe()?.canonicalize()?;
    let source_path = job.source.path.canonicalize()?;
    if !executable.starts_with(&job.target) && !source_path.starts_with(&job.target) {
        return Ok(Some(job.prepare()?));
    }
    // Only a Setup inside the target must hand off before its own file is replaced.
    let work = tempfile::Builder::new()
        .prefix("luna-local-update-")
        .tempdir()?;
    let worker = work.path().join("luna-installer-shell.exe");
    fs::copy(&executable, &worker)?;
    let payload = if source_path == executable {
        worker.clone()
    } else {
        let file = work.path().join(
            source_path
                .file_name()
                .context("payload has no file name")?,
        );
        fs::copy(source_path, &file)?;
        file
    };
    job.source = PayloadSource::from_path(payload)?;
    Command::new(&worker)
        .current_dir(work.path())
        .env("LUNA_SETUP_LANGUAGE", language.code())
        .args(job.worker_args(&worker)?)
        .spawn()
        .context("open update progress window")?;
    let _ = work.keep();
    Ok(None)
}
