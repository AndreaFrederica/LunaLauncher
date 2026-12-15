//! Update an existing Windows installation without running first-install setup.
mod in_place;
pub mod backups;

struct MaintenanceLock(PathBuf);
impl MaintenanceLock {
    fn acquire(root: &Path) -> Result<Self> {
        let name = root.file_name().context("Missing installation name")?.to_string_lossy();
        let path = root.with_file_name(format!(".{name}.luna-update.lock"));
        fs::OpenOptions::new().write(true).create_new(true).open(&path)
            .with_context(|| format!("acquire update lock at {}", path.display()))?;
        Ok(Self(path))
    }
}
impl Drop for MaintenanceLock {
    fn drop(&mut self) { let _ = fs::remove_file(&self.0); }
}

use crate::{
    archive,
    config::{self, EntryPoint, InstallConfig, InstanceLayoutMode, InstanceStoreFormat},
    platform,
    sfx::PayloadSource,
    version::{LauncherVersion, package_version, probe_launcher},
};
use anyhow::{Context, Result, bail};
use std::{
    collections::HashSet,
    fs,
    path::{Path, PathBuf},
    process::Command,
};

fn existing_config(target: &Path) -> Result<InstallConfig> {
    let local = config::load_install(target)?;
    let legacy = if local.is_none() {
        config::load()?
            .filter(|saved| saved.install_dir.canonicalize().ok().as_deref() == Some(target))
    } else {
        None
    };
    let mut saved = local.or(legacy).unwrap_or(InstallConfig {
        install_dir: target.to_path_buf(),
        installed_entries: Vec::new(),
        adjacent_setup: None,
        entry_point: EntryPoint::Classic,
        desktop_shortcuts: false,
        start_menu_shortcuts: false,
        add_to_path: false,
        keep_user_data: true,
        instance_layout: InstanceLayoutMode::Custom,
        portable_mode: false,
        data_dir: None,
        register_instance_store: false,
        instance_store_path: None,
        instance_store_format: InstanceStoreFormat::Prism,
    });
    // Settings may have changed since the last installer run. Markers win.
    let marker = target.join(".luna-data-dir");
    saved.data_dir = if marker.is_file() {
        Some(PathBuf::from(fs::read_to_string(marker)?.trim()))
    } else {
        None
    };
    saved.portable_mode = saved.data_dir.is_none()
        && !target.join(".luna-use-system-data").exists()
        && (target.join("portable.txt").exists() || target.join("UserData").is_dir());
    Ok(saved)
}

fn installed_data_root(target: &Path, saved: &InstallConfig) -> Option<PathBuf> {
    let user_data = target.join("UserData");
    std::env::var_os("LUNA_LAUNCHER_DATA")
        .or_else(|| std::env::var_os("LUNALAUNCHER_DATA_DIR"))
        .filter(|value| !value.is_empty())
        .map(PathBuf::from)
        .or_else(|| saved.data_dir.clone())
        .or_else(|| {
            saved.portable_mode.then(|| {
                if user_data.is_dir() { user_data } else { target.to_path_buf() }
            })
        })
        .or_else(|| {
            directories::BaseDirs::new().map(|dirs| dirs.data_dir().join("LunaLauncher"))
        })
        .filter(|path| path.is_absolute() && path.is_dir())
}

pub fn update_data_root(target: &Path) -> Option<PathBuf> {
    let target = target.canonicalize().ok()?;
    installed_data_root(&target, &existing_config(&target).ok()?)
}

fn protected(name: &str) -> bool {
    let normalized = name.replace('\\', "/");
    let first = normalized
        .split('/')
        .find(|part| !part.is_empty() && *part != ".")
        .unwrap_or("")
        .to_ascii_lowercase();
    matches!(
        first.as_str(),
        "userdata"
            | "portable.txt"
            | "portable.txt.disabled"
            | ".luna-data-dir"
            | ".luna-use-system-data"
            | ".luna-install.json"
            | ".luna-update.json"
            | ".luna-update.lock"
            | "lunalauncher.cfg"
            | "accounts.json"
            | "instances"
            | "assets"
            | "libraries"
            | "cache"
            | "meta"
    )
}

/// Copy and verify the affected originals before replacing any live file.
/// On activation/finalization failure the original files and runtime state return.
pub fn replace<F>(
    source: &PayloadSource,
    target: &Path,
    old_entries: &[String],
    finalize: F,
) -> Result<PathBuf>
where
    F: FnOnce(&Path, &[String]) -> Result<()>,
{
    replace_with_progress(source, target, old_entries, finalize, &mut |_, _| {})
}

pub fn can_retry_swap(error: &anyhow::Error) -> bool {
    error.downcast_ref::<in_place::FileBlocked>().is_some() && error.downcast_ref::<UnsafeToRetry>().is_none()
}

fn replace_with_progress<F>(
    source: &PayloadSource,
    target: &Path,
    old_entries: &[String],
    finalize: F,
    progress: &mut dyn FnMut(f32, &str),
) -> Result<PathBuf>
where
    F: FnOnce(&Path, &[String]) -> Result<()>,
{
    progress(0.12, "正在校验更新内容…");
    let entries = archive::list(source)?;
    if entries.iter().any(|entry| protected(entry)) {
        bail!("update payload contains installation state or UserData");
    }
    let mut unique = HashSet::new();
    for entry in &entries {
        let normalized = entry.replace('\\', "/");
        if normalized.split('/').any(|part| {
            part != "." && (part.ends_with('.') || part.ends_with(' ') || part.contains(':'))
        }) {
            bail!("update payload contains an ambiguous Windows path: {entry}");
        }
        if !unique.insert(normalized.to_lowercase()) {
            bail!("update payload contains duplicate Windows paths");
        }
    }
    let parent = target
        .parent()
        .context("installation has no parent directory")?;
    let staging = tempfile::Builder::new()
        .prefix(".luna-update-stage-")
        .tempdir_in(parent)?;
    archive::extract_with_progress(source, staging.path(), &mut |done, total| {
        progress(
            0.15 + 0.55 * done as f32 / total.max(1) as f32,
            "正在解压更新文件…",
        );
    })?;
    in_place::replace(target, staging.path(), old_entries, &entries, finalize, progress)
}

fn setup_payload(path: &Path) -> Option<PayloadSource> {
    if !fs::symlink_metadata(path).ok()?.is_file()
        || !path.extension()?.eq_ignore_ascii_case("exe")
    {
        return None;
    }
    let source = PayloadSource::from_path(path).ok()?;
    source.footer?;
    Some(source)
}

fn previous_installation(target: &Path, parent: &Path) -> Option<PathBuf> {
    #[derive(serde::Deserialize)]
    #[serde(rename_all = "camelCase")]
    struct UpdateRecord {
        backup_directory: PathBuf,
    }

    let bytes = fs::read(target.join(".luna-update.json")).ok()?;
    let record: UpdateRecord = serde_json::from_slice(&bytes).ok()?;
    let backup = record.backup_directory.canonicalize().ok()?;
    (backup.parent() == Some(parent)
        && backup.file_name()?.to_str()?.starts_with(".luna-update-backup-"))
        .then_some(backup)
}

fn find_adjacent_setup(target: &Path, recorded: Option<&Path>) -> Option<PayloadSource> {
    let parent = config::adjacent_setup_directory(target)?;
    if let Some(name) = recorded {
        if name.file_name().map(Path::new) == Some(name) {
            if let Some(source) = setup_payload(&parent.join(name)) {
                if archive::list(&source).ok()?.iter().any(|entry| entry == "lunalauncher.exe") {
                    return Some(source);
                }
            }
        }
        return None;
    }

    // Older installs have no recorded filename. Their installed shell was a
    // copy of the SFX. Follow their update backups in case it is now newer
    // than the external launch entry.
    let candidates: Vec<_> = fs::read_dir(parent)
        .ok()?
        .flatten()
        .filter_map(|entry| setup_payload(&entry.path()))
        .collect();
    let mut visited = HashSet::new();
    let mut installed_footers = Vec::new();
    let mut directory = Some(target.to_path_buf());
    while let Some(path) = directory.filter(|path| visited.insert(path.clone())) {
        if let Some(installed) = setup_payload(&path.join("luna-installer-shell.exe")) {
            installed_footers.push(installed.footer);
        }
        directory = previous_installation(&path, parent);
    }
    let mut matches = candidates
        .into_iter()
        .filter(|file| installed_footers.contains(&file.footer));
    let matched = matches.next()?;
    (matches.next().is_none() && matched.verify_hash().is_ok()).then_some(matched)
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LocalUpdate {
    UpgradeTo(LauncherVersion),
    Repair(LauncherVersion),
}

impl LocalUpdate {
    pub fn for_versions(installed: LauncherVersion, available: LauncherVersion) -> Result<Self> {
        match installed.cmp(&available) {
            std::cmp::Ordering::Less => Ok(Self::UpgradeTo(available)),
            std::cmp::Ordering::Equal => Ok(Self::Repair(available)),
            std::cmp::Ordering::Greater => {
                bail!("installed version {installed} is newer than package version {available}")
            }
        }
    }
}

#[derive(Debug)]
struct UnsafeToRetry(String);

impl std::fmt::Display for UnsafeToRetry {
    fn fmt(&self, formatter: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        formatter.write_str(&self.0)
    }
}

pub fn can_retry_as_administrator(error: &anyhow::Error) -> bool {
    error.downcast_ref::<UnsafeToRetry>().is_none()
        && error.chain().any(|cause| {
            cause.downcast_ref::<std::io::Error>().is_some_and(|io| {
                io.kind() == std::io::ErrorKind::PermissionDenied
                    || (cfg!(windows) && io.raw_os_error() == Some(1314))
            })
        })
}

pub fn refresh_user_integration(target: &Path) -> Result<()> {
    configure_user_integration(target, &existing_config(target)?)
}

fn configure_user_integration(target: &Path, saved: &InstallConfig) -> Result<()> {
    platform::configure_windows_installation(target, saved.portable_mode)?;
    platform::configure_user_path(target, saved.add_to_path && !saved.portable_mode)?;
    platform::configure_shell_shortcuts(target, saved.entry_point, saved.start_menu_shortcuts && !saved.portable_mode)
}

pub fn installed_entry(target: &Path) -> Result<EntryPoint> {
    Ok(existing_config(target)?.entry_point)
}

pub fn restart_launcher(
    target: &Path,
    entry: Option<EntryPoint>,
    data_root: Option<&Path>,
) -> Result<()> {
    let entry = match entry {
        Some(entry) => entry,
        None => existing_config(target)?.entry_point,
    };
    let executable = if entry == EntryPoint::Both {
        target.join("luna-installer-shell.exe")
    } else {
        platform::entry_targets(target, entry)[0].1.clone()
    };
    let mut command = Command::new(executable);
    command.current_dir(target);
    if let Some(data) = data_root {
        if entry == EntryPoint::Classic {
            command.arg("--dir").arg(data);
        } else {
            command.env("LUNA_LAUNCHER_DATA", data);
        }
    }
    command.spawn().context("restart updated launcher; installation backup was retained")?;
    Ok(())
}

impl LocalUpdate {
    fn version(self) -> LauncherVersion {
        match self {
            Self::UpgradeTo(version) | Self::Repair(version) => version,
        }
    }
}

pub fn apply(
    source: &PayloadSource,
    directory: &Path,
    data_root: Option<&Path>,
    restart: Option<EntryPoint>,
    launch: bool,
    local_update: Option<LocalUpdate>,
) -> Result<()> {
    apply_with_progress(
        source,
        directory,
        data_root,
        restart,
        launch,
        local_update,
        true,
        &mut |_, _| {},
    )
}

pub fn apply_with_progress(
    source: &PayloadSource,
    directory: &Path,
    data_root: Option<&Path>,
    restart: Option<EntryPoint>,
    launch: bool,
    local_update: Option<LocalUpdate>,
    configure_user: bool,
    progress: &mut dyn FnMut(f32, &str),
) -> Result<()> {
    use std::io::Write;
    if data_root.is_some_and(|path| !path.is_absolute() || !path.is_dir()) {
        bail!("update data root must be an existing absolute directory");
    }
    let mut last_stage = String::new();
    let mut report = |fraction, text: &str| {
        if text != last_stage {
            if let Some(data) = data_root {
                if let Ok(mut log) = fs::OpenOptions::new()
                    .create(true)
                    .append(true)
                    .open(data.join("logs/prism_launcher_update.log"))
                {
                    let _ = writeln!(log, "{text}");
                }
            }
            last_stage = text.to_owned();
        }
        progress(fraction, text);
    };
    let progress: &mut dyn FnMut(f32, &str) = &mut report;
    let target = directory
        .canonicalize()
        .context("resolve existing installation")?;
    if target.parent().is_none() || target.file_name().is_none() {
        bail!("refusing to update a filesystem root");
    }
    if !target.join("lunalauncher.exe").is_file() && !(local_update.is_some() && crate::version::recorded_version(&target).is_some()) {
        bail!("target is not a Windows Luna installation");
    }
    if std::env::current_exe()?.canonicalize()?.starts_with(&target)
    {
        bail!("run the update package from outside the installation directory");
    }
    let mut saved = existing_config(&target)?;
    let entry = restart.unwrap_or(saved.entry_point);
    let entries = archive::list(source)?;
    let expected_version = package_version(source)?;
    if let Some(confirmed) = local_update
        && Some(confirmed.version()) != expected_version
    {
        bail!("the update package changed after confirmation");
    }
    if !entries.iter().any(|name| name == "lunalauncher.exe") {
        bail!("update package is missing the launcher executable");
    }
    if (target.join("luna-neo-ui.exe").is_file()
        || matches!(saved.entry_point, EntryPoint::Neo | EntryPoint::Both))
        && !entries.iter().any(|name| name == "luna-neo-ui.exe")
    {
        bail!("update package would remove the installed Neo UI");
    }
    for (_, exe) in platform::entry_targets(&target, entry) {
        if !entries
            .iter()
            .any(|name| Some(name.as_str()) == exe.file_name().and_then(|n| n.to_str()))
        {
            bail!("update package does not include the selected UI");
        }
    }
    progress(0.05, "等待当前安装的启动器退出（最长 120 秒）…");
    platform::wait_for_installation_exit(&target)?;
    // Share the sibling maintenance lock with the uninstaller.
    let _lock = MaintenanceLock::acquire(&target)?;
    let result = (|| {
        if let Some(confirmed) = local_update {
            let installed = crate::version::version_before_repair(&target)?;
            match confirmed {
                LocalUpdate::UpgradeTo(expected) if installed >= expected => {
                    bail!("installed version {installed} is already at least {expected}");
                }
                LocalUpdate::Repair(expected) if installed != expected => {
                    bail!("installed version changed to {installed}; repair was confirmed for {expected}");
                }
                _ => {}
            }
        }
        let old_entries = saved.installed_entries.clone();
        let sfx = source.footer.is_some();
        let adjacent = if sfx {
            find_adjacent_setup(&target, saved.adjacent_setup.as_deref())
        } else {
            None
        };
        let mut pending_setup = None;
        if let Some(old) = adjacent {
            saved.adjacent_setup = old.path.file_name().map(PathBuf::from);
            if old.path.canonicalize()? != source.path.canonicalize()? {
                let parent = old.path.parent().context("Setup has no parent directory")?;
                let mut staged = tempfile::NamedTempFile::new_in(parent)?;
                std::io::copy(&mut fs::File::open(&source.path)?, &mut staged)?;
                staged.as_file().sync_all()?;
                pending_setup = Some((staged, old));
            }
        }
        let backup = replace_with_progress(
            source,
            &target,
            &old_entries,
            |new, entries| {
                let shell = new.join("luna-installer-shell.exe");
                if sfx {
                    source.copy_stub_to(&shell)?;
                } else {
                    PayloadSource::from_path(std::env::current_exe()?)?.copy_stub_to(&shell)?;
                }
                // Keep setup choices; updating never calls configure_launcher or migration.
                saved.installed_entries = entries.to_vec();
                config::save_install(&saved)?;
                let installed = probe_launcher(&new.join("lunalauncher.exe"))?;
                if let Some(expected) = expected_version {
                    if installed != expected {
                        bail!("updated launcher reports {installed}, expected {expected}");
                    }
                }
                if configure_user {
                    configure_user_integration(new, &saved)
                        .context(UnsafeToRetry("refresh current-user setup integration".into()))?;
                }
                fs::write(
                    new.join(".luna-update.json"),
                    serde_json::to_vec_pretty(&serde_json::json!({
                        "status": "installed", "restartEntry": entry,
                    }))?,
                )?;
                // Commit the outside entry after the new installation has
                // passed verification. A failed replace still allows rollback.
                if let Some((staged, old)) = pending_setup {
                    if setup_payload(&old.path).is_none_or(|current| current.footer != old.footer) {
                        bail!("Setup changed during the update: {}", old.path.display());
                    }
                    staged.persist(&old.path).with_context(|| {
                        format!("replace Setup at {}; close it before updating", old.path.display())
                    })?;
                }
                Ok(())
            },
            progress,
        )?;
        eprintln!("Previous installation retained at {}", backup.display());
        let _ = fs::write(
            target.join(".luna-update.json"),
            serde_json::to_vec_pretty(&serde_json::json!({
                "backupDirectory": backup, "status": "installed", "restartEntry": entry,
            }))?,
        );
        if let Some(data) = data_root {
            if let Ok(mut log) = fs::OpenOptions::new()
                .create(true)
                .append(true)
                .open(data.join("logs/prism_launcher_update.log"))
            {
                let _ = writeln!(
                    log,
                    "Previous installation retained at {}",
                    backup.display()
                );
            }
        }
        let manual_data = if data_root.is_none() && local_update.is_some() {
            installed_data_root(&target, &saved)
        } else {
            None
        };
        if let Some(data) = data_root.or(manual_data.as_deref()) {
            let _ = fs::remove_file(data.join(".prism_launcher_update.fail"));
            let _ = fs::write(
                data.join(".lunalauncher_update.success"),
                "Windows installation updated\n",
            );
        }
        if launch {
            progress(0.98, "更新完成，正在重新启动…");
            restart_launcher(&target, Some(entry), data_root)
                .context(UnsafeToRetry("the update was installed".into()))?;
        }
        Ok(())
    })();
    drop(_lock);
    if result.is_ok() {
        progress(1.0, "更新完成");
    }
    result
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn update_preserves_runtime_state_removes_obsolete_files_and_retains_backup() {
        let root = tempfile::tempdir().unwrap();
        let target = root.path().join("程序 (2)");
        let payload = root.path().join("payload");
        fs::create_dir_all(target.join("UserData/instances")).unwrap();
        fs::create_dir(&payload).unwrap();
        for (name, data) in [
            ("old.dll", "old"),
            ("launcher.exe", "v1"),
            (".luna-data-dir", "D:/custom"),
            ("UserData/instances/world", "save"),
            ("custom.json5", "overlay"),
        ] {
            fs::write(target.join(name), data).unwrap();
        }
        fs::write(payload.join("launcher.exe"), "v2").unwrap();
        let zip = root.path().join("new.zip");
        archive::create_zip(&payload, &zip).unwrap();
        let backup = replace(
            &PayloadSource::from_path(zip).unwrap(),
            &target,
            &["old.dll".into(), "launcher.exe".into()],
            |_, _| Ok(()),
        )
        .unwrap();
        assert_eq!(
            fs::read_to_string(target.join("launcher.exe")).unwrap(),
            "v2"
        );
        assert!(!target.join("old.dll").exists());
        assert!(backup.join("old.dll").exists());
        assert_eq!(
            fs::read_to_string(target.join("UserData/instances/world")).unwrap(),
            "save"
        );
        assert_eq!(
            fs::read_to_string(target.join(".luna-data-dir")).unwrap(),
            "D:/custom"
        );
        assert!(target.join("custom.json5").exists());
    }
    #[test]
    fn finalization_failure_restores_old_program_and_userdata() {
        let root = tempfile::tempdir().unwrap();
        let target = root.path().join("installed");
        let payload = root.path().join("payload");
        fs::create_dir_all(target.join("UserData")).unwrap();
        fs::create_dir(&payload).unwrap();
        fs::write(target.join("app.exe"), "v1").unwrap();
        fs::write(target.join("UserData/world"), "save").unwrap();
        fs::write(target.join(".luna-install.json"), "original-record").unwrap();
        fs::write(target.join("luna-installer-shell.exe"), "old-shell").unwrap();
        fs::write(payload.join("app.exe"), "v2").unwrap();
        let zip = root.path().join("new.zip");
        archive::create_zip(&payload, &zip).unwrap();
        assert!(
            replace(
                &PayloadSource::from_path(zip).unwrap(),
                &target,
                &["app.exe".into()],
                |new, _| {
                    fs::write(new.join(".luna-install.json"), "new-record")?;
                    fs::write(new.join("luna-installer-shell.exe"), "new-shell")?;
                    bail!("simulated registration failure")
                }
            )
            .is_err()
        );
        assert_eq!(fs::read_to_string(target.join("app.exe")).unwrap(), "v1");
        assert_eq!(
            fs::read_to_string(target.join("UserData/world")).unwrap(),
            "save"
        );
        assert_eq!(
            fs::read_to_string(target.join(".luna-install.json")).unwrap(),
            "original-record"
        );
        assert_eq!(
            fs::read_to_string(target.join("luna-installer-shell.exe")).unwrap(),
            "old-shell"
        );
    }

    #[test]
    fn rejects_state_payload_and_corrupt_zip_without_touching_installation() {
        use std::io::Write;
        let root = tempfile::tempdir().unwrap();
        let target = root.path().join("installed");
        fs::create_dir(&target).unwrap();
        fs::write(target.join("app.exe"), "v1").unwrap();
        let zip = root.path().join("state.zip");
        for name in [
            "UserData/world",
            "userdata/world",
            r".\UserData\world",
            ".luna-install.json",
        ] {
            let mut writer = zip::ZipWriter::new(fs::File::create(&zip).unwrap());
            writer
                .start_file(name, zip::write::SimpleFileOptions::default())
                .unwrap();
            writer.write_all(b"must not overwrite").unwrap();
            writer.finish().unwrap();
            assert!(
                replace(
                    &PayloadSource::from_path(&zip).unwrap(),
                    &target,
                    &[],
                    |_, _| Ok(())
                )
                .is_err()
            );
        }
        fs::write(&zip, "not a ZIP archive").unwrap();
        assert!(
            replace(
                &PayloadSource::from_path(&zip).unwrap(),
                &target,
                &[],
                |_, _| Ok(())
            )
            .is_err()
        );
        assert_eq!(fs::read_to_string(target.join("app.exe")).unwrap(), "v1");
    }

    #[test]
    fn moved_installation_uses_own_record_and_current_data_markers() {
        let root = tempfile::tempdir().unwrap();
        let target = root.path().canonicalize().unwrap();
        let mut saved: InstallConfig = serde_json::from_str(
            r#"{"install_dir":"old/location","entry_point":"neo","portable_mode":false}"#,
        )
        .unwrap();
        saved.install_dir = target.clone();
        config::save_install(&saved).unwrap();
        fs::create_dir(target.join("UserData")).unwrap();
        let detected = existing_config(&target).unwrap();
        assert_eq!(detected.entry_point, EntryPoint::Neo);
        assert!(detected.portable_mode);
        fs::write(target.join(".luna-use-system-data"), "").unwrap();
        assert!(!existing_config(&target).unwrap().portable_mode);
        fs::write(target.join(".luna-data-dir"), "D:/external data").unwrap();
        assert_eq!(
            existing_config(&target).unwrap().data_dir,
            Some(PathBuf::from("D:/external data"))
        );
    }

    #[cfg(windows)]
    #[test]
    fn update_never_moves_locked_root_and_copies_originals_before_commit() {
        use std::os::windows::fs::OpenOptionsExt;
        let dir = tempfile::tempdir().unwrap();
        let target = dir.path().join("app");
        let stage = dir.path().join("stage");
        fs::create_dir(&target).unwrap();
        fs::create_dir(&stage).unwrap();
        fs::write(target.join("a"), "original").unwrap();
        fs::write(stage.join("a"), "new").unwrap();
        let _lock = fs::OpenOptions::new().read(true).share_mode(3).custom_flags(0x02000000).open(&target).unwrap();
        let mut checked = false;
        let backup = in_place::replace(&target, &stage, &[], &["a".into()], |_,_| Ok(()), &mut |_, phase| {
            if !checked && phase == "正在逐文件替换程序…" {
                assert_eq!(fs::read(target.join("a")).unwrap(), b"original");
                let copy = fs::read_dir(dir.path()).unwrap().flatten().find(|d| d.file_name().to_string_lossy().starts_with(".luna-update-backup-")).unwrap();
                assert_eq!(fs::read(copy.path().join("a")).unwrap(), b"original");
                checked = true;
            }
        }).unwrap();
        assert!(checked);
        assert_eq!(fs::read(target.join("a")).unwrap(), b"new");
        assert_eq!(fs::read(backup.join("a")).unwrap(), b"original");
    }

    #[test]
    fn permission_retry_requires_a_recoverable_update_failure() {
        let denied = || anyhow::Error::new(std::io::Error::from(std::io::ErrorKind::PermissionDenied));
        assert!(can_retry_as_administrator(&denied().context("move installation")));
        assert!(!can_retry_as_administrator(&denied().context(UnsafeToRetry("backup must be recovered".into()))));
        assert!(!can_retry_as_administrator(&anyhow::anyhow!("corrupt payload")));
        #[cfg(windows)]
        {
            assert!(can_retry_as_administrator(&std::io::Error::from_raw_os_error(5).into()));
            assert!(!can_retry_as_administrator(&std::io::Error::from_raw_os_error(32).into()));
        }
    }
}
