use anyhow::{Context, Result, ensure};
use luna_installer_shell::{config, platform, sfx::PayloadSource};
use std::{
    collections::BTreeSet,
    fs, io,
    path::{Path, PathBuf},
};

const SHELL: &str = if cfg!(windows) {
    "luna-installer-shell.exe"
} else {
    "luna-installer-shell"
};

pub(crate) fn target(path: &Path) -> Result<PathBuf> {
    let path = path
        .canonicalize()
        .context("resolve installation directory")?;
    ensure!(
        path.is_dir() && path.parent().is_some(),
        "invalid installation directory"
    );
    Ok(path)
}

fn record(root: &Path) -> Result<(config::InstallConfig, bool)> {
    plain(root, Path::new(config::INSTALL_RECORD))?;
    let legacy = config::load()
        .ok()
        .flatten()
        .filter(|c| c.install_dir.canonicalize().ok().as_deref() == Some(root));
    let local = config::load_install(root)?
        .or_else(|| legacy.clone())
        .context("no Luna installation record")?;
    Ok((local, legacy.is_some()))
}

pub(crate) fn can_purge(root: &Path) -> bool {
    record(root).is_ok_and(|(r, _)| r.portable_mode)
        && plain(root, Path::new("UserData")).is_ok_and(|m| m.is_some_and(|m| m.is_dir()))
}

pub(crate) fn relocate(root: &Path, purge: bool, silent: bool) -> Result<bool> {
    let executable = std::env::current_exe()?.canonicalize()?;
    if !cfg!(windows) || !executable.starts_with(root) {
        return Ok(false);
    }
    let directory = tempfile::Builder::new()
        .prefix("luna-uninstall-")
        .tempdir()?;
    ensure!(
        !directory.path().canonicalize()?.starts_with(root),
        "temporary directory is inside installation"
    );
    let worker = directory.path().join(SHELL);
    PayloadSource::from_path(executable)?.copy_stub_to(&worker)?;
    let mut command = std::process::Command::new(worker);
    command
        .current_dir(directory.path())
        .arg("--uninstall")
        .arg(root);
    if purge {
        command.arg("--purge");
    }
    if silent {
        command.arg("--silent");
    }
    command
        .spawn()
        .context("start uninstaller outside the installation")?;
    let _ = directory.keep();
    Ok(true)
}

fn plain(root: &Path, relative: &Path) -> Result<Option<fs::Metadata>> {
    let mut path = root.to_owned();
    let mut found = None;
    for part in relative.components() {
        let std::path::Component::Normal(part) = part else {
            anyhow::bail!("unsafe installation path: {}", relative.display());
        };
        path.push(part);
        match fs::symlink_metadata(&path) {
            Ok(meta) => {
                #[cfg(windows)]
                let linked = {
                    use std::os::windows::fs::MetadataExt;
                    meta.file_attributes() & 0x400 != 0
                };
                #[cfg(not(windows))]
                let linked = meta.file_type().is_symlink();
                ensure!(!linked, "refusing to follow link {}", path.display());
                found = Some(meta);
            }
            Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(None),
            Err(e) => return Err(e).with_context(|| format!("inspect {}", path.display())),
        }
    }
    Ok(found)
}

fn remove_file(root: &Path, relative: &Path) -> Result<()> {
    if plain(root, relative)?.is_some_and(|m| m.is_file()) {
        let path = root.join(relative);
        fs::remove_file(&path).with_context(|| {
            format!(
                "remove {}; close programs using it and retry",
                path.display()
            )
        })?;
    }
    Ok(())
}

fn remove_payload(root: &Path, entries: &[String], report: &mut dyn FnMut(f32)) -> Result<()> {
    let mut paths = Vec::new();
    for entry in entries {
        let normalized = entry.replace('\\', "/");
        let name = normalized.trim_end_matches('/');
        let parts = name.split('/');
        ensure!(
            parts
                .clone()
                .all(|s| !s.is_empty() && !s.ends_with(['.', ' ']) && !s.contains([':', '\0'])),
            "unsafe installation manifest entry: {entry}"
        );
        let first = parts
            .clone()
            .next()
            .unwrap_or_default()
            .to_ascii_lowercase();
        if !matches!(
            first.as_str(),
            "userdata"
                | "instances"
                | "assets"
                | "libraries"
                | "cache"
                | "meta"
                | "accounts.json"
                | "lunalauncher.cfg"
                | ".luna-install.json"
                | "luna-installer-shell.exe"
                | "luna-installer-shell"
        ) {
            let path = PathBuf::from(name);
            plain(root, &path)?;
            paths.push((path, normalized.ends_with('/')));
        }
    }
    let mut dirs = BTreeSet::new();
    for (i, (path, directory)) in paths.iter().enumerate() {
        if !directory {
            remove_file(root, path)?;
        }
        for parent in path
            .ancestors()
            .skip(usize::from(!directory))
            .filter(|p| !p.as_os_str().is_empty())
        {
            dirs.insert((parent.components().count(), parent));
        }
        report(0.05 + 0.75 * (i + 1) as f32 / paths.len().max(1) as f32);
    }
    for (_, path) in dirs.into_iter().rev() {
        if plain(root, path)?.is_some_and(|m| m.is_dir()) {
            match fs::remove_dir(root.join(path)) {
                Ok(()) => (),
                Err(e)
                    if matches!(
                        e.kind(),
                        io::ErrorKind::DirectoryNotEmpty | io::ErrorKind::NotFound
                    ) =>
                {
                    ()
                }
                Err(e) => {
                    return Err(e)
                        .with_context(|| format!("remove empty directory {}", path.display()));
                }
            }
        }
    }
    Ok(())
}

struct Lock(PathBuf, Option<fs::File>);
impl Drop for Lock {
    fn drop(&mut self) {
        drop(self.1.take());
        let _ = fs::remove_file(&self.0);
    }
}

pub(crate) fn run(path: &Path, purge: bool, report: &mut dyn FnMut(f32)) -> Result<()> {
    let root = target(path)?;
    let lock = root.with_file_name(format!(
        ".{}.luna-update.lock",
        root.file_name().unwrap().to_string_lossy()
    ));
    let handle = fs::OpenOptions::new()
        .create_new(true)
        .write(true)
        .open(&lock)
        .context("lock installation for maintenance")?;
    let _lock = Lock(lock, Some(handle));
    let (record, legacy) = record(&root)?;
    ensure!(
        !record.installed_entries.is_empty(),
        "no installed file manifest; repair this installation before uninstalling"
    );
    ensure!(
        !purge || record.portable_mode,
        "only portable UserData can be deleted"
    );
    if purge {
        plain(&root, Path::new("UserData"))?;
    }
    #[cfg(windows)]
    {
        if std::env::current_dir()?.canonicalize()?.starts_with(&root) {
            std::env::set_current_dir(root.parent().unwrap())?;
        }
        platform::wait_for_installation_exit(&root)?;
    }
    remove_payload(&root, &record.installed_entries, report)?;
    if purge && plain(&root, Path::new("UserData"))?.is_some_and(|m| m.is_dir()) {
        fs::remove_dir_all(root.join("UserData")).context("remove portable UserData")?;
    }
    for name in [
        "portable.txt",
        ".luna-use-system-data",
        ".luna-data-dir",
        ".luna-update.json",
    ] {
        remove_file(&root, Path::new(name))?;
    }
    report(0.90);
    if !record.portable_mode || record.desktop_shortcuts || record.start_menu_shortcuts {
        platform::remove_shortcuts(
            &root,
            record.entry_point,
            record.desktop_shortcuts,
            record.start_menu_shortcuts,
        )?;
    }
    platform::configure_user_path(&root, false)?;
    platform::remove_windows_installation(&root)?;
    if legacy {
        config::reset()?;
    }
    remove_file(&root, Path::new(SHELL))?;
    remove_file(&root, Path::new(config::INSTALL_RECORD))?;
    let _ = fs::remove_dir(&root); // Unknown files or preserved data can keep it alive.
    report(1.0);
    Ok(())
}

#[cfg(test)]
#[test]
fn only_manifest_files_are_removed() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    for name in [
        "runtime/owned.dll",
        "runtime/custom.ini",
        "UserData/save",
        "instances/world",
    ] {
        let path = root.join(name);
        fs::create_dir_all(path.parent().unwrap()).unwrap();
        fs::write(path, []).unwrap();
    }
    remove_payload(
        root,
        &[
            "runtime/owned.dll".into(),
            "UserData/save".into(),
            "instances/world".into(),
        ],
        &mut |_| {},
    )
    .unwrap();
    assert!(!root.join("runtime/owned.dll").exists());
    assert!(
        remove_payload(
            root,
            &["runtime/custom.ini".into(), "../escape".into()],
            &mut |_| {}
        )
        .is_err()
    );
    for name in ["runtime/custom.ini", "UserData/save", "instances/world"] {
        assert!(root.join(name).is_file());
    }
}
