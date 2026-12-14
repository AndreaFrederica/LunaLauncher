//! A Windows handle on a save, log, or the root directory can block a tree
//! rename even when every file in the program package can be replaced.
use super::*;
use anyhow::ensure;
use std::collections::BTreeMap;

#[derive(Debug)]
pub(super) struct FileBlocked(PathBuf);
impl std::fmt::Display for FileBlocked {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "无法替换 / Cannot replace {}", self.0.display())
    }
}

const GENERATED: [&str; 3] = [
    "luna-installer-shell.exe",
    ".luna-install.json",
    ".luna-update.json",
];

fn validate(root: &Path, relative: &Path) -> Result<()> {
    let mut full = root.to_path_buf();
    for component in relative.components() {
        let std::path::Component::Normal(part) = component else {
            bail!("invalid update path: {}", relative.display());
        };
        let name = part.to_string_lossy();
        ensure!(
            !name.contains(':') && !name.ends_with([' ', '.']),
            "ambiguous update path: {name}"
        );
        full.push(part);
        let metadata = match fs::symlink_metadata(&full) {
            Ok(meta) => meta,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => break,
            Err(e) => return Err(e).with_context(|| format!("inspect {}", full.display())),
        };
        #[cfg(windows)]
        {
            use std::os::windows::fs::MetadataExt;
            ensure!(
                metadata.file_attributes() & 0x400 == 0,
                "linked update path: {}",
                full.display()
            );
        }
        ensure!(
            !metadata.is_symlink(),
            "linked update path: {}",
            full.display()
        );
    }
    Ok(())
}

pub(super) fn replace<F>(
    root: &Path,
    stage: &Path,
    old: &[String],
    entries: &[String],
    finalize: F,
    progress: &mut dyn FnMut(f32, &str),
) -> Result<PathBuf>
where
    F: FnOnce(&Path, &[String]) -> Result<()>,
{
    progress(0.70, "正在备份并校验程序文件…");
    let mut files = BTreeMap::new();
    for name in old.iter().chain(entries) {
        let name = name.replace('\\', "/");
        ensure!(
            !name.split('/').any(|s| s == ".." || s.contains(':')) && !name.starts_with('/'),
            "invalid manifest entry: {name}"
        );
        if protected(&name) || name.ends_with('/') {
            continue;
        }
        let path = PathBuf::from(&name);
        if stage.join(&path).is_dir() {
            continue;
        }
        files.insert(name.to_lowercase(), path);
    }
    for name in GENERATED {
        files.insert(name.into(), PathBuf::from(name));
    }
    for path in files.values() {
        validate(root, path)?;
        ensure!(
            !root.join(path).is_dir(),
            "directory conflicts with update: {}",
            path.display()
        );
    }
    let backup = tempfile::Builder::new()
        .prefix(".luna-update-backup-")
        .tempdir_in(root.parent().context("missing installation parent")?)?;
    // No mutation of the live installation until all copies have been verified.
    for (i, relative) in files.values().enumerate() {
        let live = root.join(relative);
        if live.try_exists()? {
            let copy = backup.path().join(relative);
            fs::create_dir_all(copy.parent().unwrap())?;
            verified_copy(&live, &copy).with_context(|| FileBlocked(live))?;
        }
        progress(
            0.70 + 0.1 * (i + 1) as f32 / files.len() as f32,
            "正在备份并校验程序文件…",
        );
    }
    let mut activated = Vec::new();
    let mut created = Vec::new();
    let result = (|| -> Result<()> {
        progress(0.80, "正在逐文件替换程序…");
        for (i, relative) in files.values().enumerate() {
            let source = stage.join(relative);
            let live = root.join(relative);
            validate(root, relative)?;
            if source.is_file() {
                let missing: Vec<_> = live
                    .ancestors()
                    .skip(1)
                    .take_while(|p| *p != root && !p.exists())
                    .map(Path::to_owned)
                    .collect();
                for dir in missing.into_iter().rev() {
                    fs::create_dir(&dir)?;
                    created.push(dir);
                }
                fs::rename(source, &live).with_context(|| FileBlocked(live.clone()))?;
            } else if GENERATED.iter().any(|name| relative == Path::new(name))
                || !live.try_exists()?
            {
                continue;
            } else {
                fs::remove_file(&live).with_context(|| FileBlocked(live.clone()))?;
            }
            activated.push(relative.clone());
            progress(
                0.80 + 0.09 * (i + 1) as f32 / files.len() as f32,
                "正在逐文件替换程序…",
            );
        }
        progress(0.9, "正在验证程序并更新系统注册…");
        activated.extend(GENERATED.map(PathBuf::from));
        finalize(root, entries)
    })();
    if let Err(error) = result {
        progress(0.9, "更新失败，正在恢复原来的程序…");
        let mut failures = Vec::new();
        for relative in activated.iter().rev() {
            if let Err(e) = restore(root, backup.path(), relative) {
                failures.push(format!("{}: {e:#}", relative.display()));
            }
        }
        for dir in created.iter().rev() {
            let _ = fs::remove_dir(dir);
        }
        if !failures.is_empty() {
            return Err(error.context(UnsafeToRetry(format!(
                "rollback failed ({}); recover from {}",
                failures.join("; "),
                backup.keep().display()
            ))));
        }
        return Err(error.context("update failed; previous installation restored"));
    }
    Ok(backup.keep())
}

fn verified_copy(source: &Path, destination: &Path) -> Result<()> {
    use sha2::{Digest, Sha256};
    let digest = |file: &Path| -> Result<_> {
        let mut hash = Sha256::new();
        std::io::copy(&mut fs::File::open(file)?, &mut hash)?;
        Ok(hash.finalize())
    };
    fs::copy(source, destination)?;
    ensure!(
        digest(source)? == digest(destination)?,
        "backup verification failed: {}",
        source.display()
    );
    Ok(())
}

fn restore(root: &Path, backup: &Path, relative: &Path) -> Result<()> {
    validate(root, relative)?;
    let live = root.join(relative);
    let original = backup.join(relative);
    if original.try_exists()? {
        let temp = tempfile::NamedTempFile::new_in(live.parent().unwrap())?.into_temp_path();
        verified_copy(&original, &temp)?;
        temp.persist(live)?;
    } else if live.try_exists()? {
        fs::remove_file(live)?;
    }
    Ok(())
}
