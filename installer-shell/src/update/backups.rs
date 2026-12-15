//! Only manage verified program snapshots reachable from this installation.
use super::*;
use anyhow::ensure;
use std::io::Write;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Backup {
    pub path: PathBuf,
    pub version: String,
    pub bytes: u64,
    files: Vec<PathBuf>,
    dirs: Vec<PathBuf>,
}

fn plain(path: &Path) -> Result<fs::Metadata> {
    let meta = fs::symlink_metadata(path)?;
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        ensure!(
            meta.file_attributes() & 0x400 == 0,
            "Linked path: {}",
            path.display()
        );
    }
    ensure!(!meta.is_symlink(), "Linked path: {}", path.display());
    Ok(meta)
}

fn inspect(item: &mut Backup, dir: &Path, allowed: &HashSet<PathBuf>) -> Result<()> {
    for entry in fs::read_dir(dir)? {
        let path = entry?.path();
        let meta = plain(&path)?;
        let rel = path.strip_prefix(&item.path)?;
        if meta.is_dir() {
            ensure!(
                !protected(&rel.to_string_lossy()),
                "Protected folder: {}",
                path.display()
            );
            inspect(item, &path, allowed)?;
            item.dirs.push(path);
        } else {
            ensure!(
                meta.is_file() && allowed.contains(rel),
                "Unexpected backup file: {}",
                path.display()
            );
            item.bytes += meta.len();
            item.files.push(path);
        }
    }
    Ok(())
}

fn record(dir: &Path) -> Result<Option<serde_json::Value>> {
    let path = dir.join(".luna-update.json");
    if !path.try_exists()? {
        return Ok(None);
    }
    ensure!(plain(&path)?.is_file(), "Invalid update record");
    Ok(Some(serde_json::from_slice(&fs::read(path)?)?))
}

pub fn list(target: &Path) -> Result<Vec<Backup>> {
    let root = target.canonicalize()?;
    let parent = root.parent().context("Missing parent")?;
    let mut current = root.clone();
    let mut seen = HashSet::from([root.clone()]);
    let mut result = Vec::new();
    while let Some(info) = record(&current)? {
        let Some(name) = info["backupDirectory"].as_str() else {
            break;
        };
        let path = PathBuf::from(name);
        if !path.is_absolute() || !path.try_exists()? {
            break;
        }
        ensure!(plain(&path)?.is_dir(), "Invalid backup folder");
        let path = path.canonicalize()?;
        ensure!(
            path.parent() == Some(parent)
                && path
                    .file_name()
                    .and_then(|n| n.to_str())
                    .is_some_and(|n| n.starts_with(".luna-update-backup-"))
                && seen.insert(path.clone()),
            "Invalid backup chain"
        );
        let manifest = path.join(config::INSTALL_RECORD);
        ensure!(plain(&manifest)?.is_file(), "Missing backup manifest");
        // load_install relocates the owner to the current directory. Read the original owner instead.
        let saved: InstallConfig = serde_json::from_slice(&fs::read(manifest)?)?;
        ensure!(
            saved.install_dir.canonicalize()? == root && !saved.installed_entries.is_empty(),
            "Backup owner mismatch"
        );
        let mut allowed: HashSet<_> = saved
            .installed_entries
            .iter()
            .filter(|f| !protected(f))
            .map(PathBuf::from)
            .collect();
        allowed.extend(
            [
                config::INSTALL_RECORD,
                ".luna-update.json",
                "luna-installer-shell.exe",
            ]
            .map(PathBuf::from),
        );
        let mut item = Backup {
            path: path.clone(),
            version: String::new(),
            bytes: 0,
            files: vec![],
            dirs: vec![],
        };
        inspect(&mut item, &path, &allowed)?;
        item.files.sort();
        item.dirs.sort_by(|a, b| b.cmp(a));
        item.version = fs::read_to_string(path.join(crate::version::PACKAGE_ENTRY))
            .ok()
            .and_then(|s| LauncherVersion::parse(s.trim()))
            .map(|v| v.to_string())
            .unwrap_or_else(|| "—".into());
        current = path;
        result.push(item);
    }
    Ok(result)
}

pub fn delete(target: &Path, selected: &[Backup]) -> Result<Vec<Backup>> {
    let root = target.canonicalize()?;
    let _lock = MaintenanceLock::acquire(&root)?;
    let chain = list(&root)?;
    ensure!(
        !selected.is_empty() && selected.iter().all(|s| chain.contains(s)),
        "Backup list changed. Refresh and try again."
    );
    let mut previous = root.clone();
    for (index, item) in chain.iter().enumerate() {
        if !selected.contains(item) {
            previous = item.path.clone();
            continue;
        }
        let mut info = record(&previous)?.context("Missing update record")?;
        ensure!(
            Path::new(info["backupDirectory"].as_str().context("Missing backup")?)
                .canonicalize()?
                == item.path,
            "Backup changed"
        );
        if let Some(next) = chain.get(index + 1) {
            info["backupDirectory"] = serde_json::json!(next.path)
        } else {
            info.as_object_mut().unwrap().remove("backupDirectory");
        }
        let mut pending = tempfile::NamedTempFile::new_in(&previous)?;
        pending.write_all(&serde_json::to_vec_pretty(&info)?)?;
        pending.as_file().sync_all()?;
        let records = [
            item.path.join(config::INSTALL_RECORD),
            item.path.join(".luna-update.json"),
        ];
        for path in &item.files {
            if !records.contains(path) {
                fs::remove_file(path)?;
            }
        }
        for dir in &item.dirs {
            fs::remove_dir(dir)?;
        }
        pending.persist(previous.join(".luna-update.json"))?;
        for path in records {
            if path.try_exists()? {
                fs::remove_file(path)?;
            }
        }
        fs::remove_dir(&item.path)?;
    }
    list(&root)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn cleanup_is_scoped_and_preserves_history() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let root = temp.path().join("Luna");
        fs::create_dir(&root)?;
        let mut prev = root.clone();
        for index in 0..4 {
            let path = temp.path().join(format!(".luna-update-backup-{index}"));
            fs::create_dir(&path)?;
            fs::write(
                prev.join(".luna-update.json"),
                serde_json::to_vec(
                    &serde_json::json!({"backupDirectory":path,"status":"installed"}),
                )?,
            )?;
            fs::write(
                path.join(config::INSTALL_RECORD),
                serde_json::to_vec(
                    &serde_json::json!({"install_dir":root,"installed_entries":["app.dll"]}),
                )?,
            )?;
            fs::write(path.join("app.dll"), "data")?;
            prev = path;
        }
        let chain = list(&root)?;
        assert_eq!(chain.len(), 4);
        let lock = MaintenanceLock::acquire(&root)?;
        assert!(delete(&root, &chain[1..3]).is_err());
        drop(lock);
        fs::write(prev.join("accounts.json"), "protected")?;
        assert!(delete(&root, &chain[1..3]).is_err());
        assert!(chain[1].path.exists());
        fs::remove_file(prev.join("accounts.json"))?;
        let left = delete(&root, &chain[1..3])?;
        assert_eq!(left.len(), 2);
        assert_eq!(left[1].path, chain[3].path);
        assert!(delete(&root, &chain[1..3]).is_err());
        assert!(delete(&root, &left)?.is_empty());
        assert_eq!(record(&root)?.unwrap()["status"], "installed");
        Ok(())
    }
}
