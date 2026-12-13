use std::collections::HashSet;
use std::fs::{self, File};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::{Component, Path, PathBuf};

use anyhow::{Context, Result, bail};
use sevenz_rust2::{ArchiveEntry, ArchiveReader, Password};
use zip::write::{SimpleFileOptions, ZipWriter};
use zip::{CompressionMethod, ZipArchive};

use crate::sfx::PayloadSource;

pub fn list(source: &PayloadSource) -> Result<Vec<String>> {
    source.verify_hash()?;
    if is_seven_zip(source)? {
        let archive = open_seven_zip(source)?;
        return seven_zip_names(&archive);
    }
    let mut archive =
        ZipArchive::new(source.open_reader()?).context("payload is not a readable ZIP archive")?;
    let mut names = Vec::with_capacity(archive.len());
    let mut seen = HashSet::with_capacity(archive.len());
    for index in 0..archive.len() {
        let entry = archive.by_index(index)?;
        validate_utf8_name(entry.name_raw())?;
        let relative = validate_entry_name(entry.name())?;
        if !seen.insert(relative) {
            bail!("payload contains duplicate entry: {}", entry.name());
        }
        names.push(entry.name().to_owned());
    }
    Ok(names)
}

/// Read one UTF-8 named file from the payload without extracting the archive.
///
/// The installer uses this for resources that belong to the shell itself, such
/// as the bundled Chinese font. Keeping the resource in the normal payload
/// keeps the shell executable small while still making the SFX self-contained.
pub fn read_optional_entry(source: &PayloadSource, name: &str, max_size: u64) -> Result<Option<Vec<u8>>> {
    source.verify_hash()?;
    if is_seven_zip(source)? {
        let mut archive = open_seven_zip(source)?;
        seven_zip_names(&archive)?;
        let Some(file) = archive.archive().files.iter().find(|file| file.name().replace('\\', "/") == name) else {
            return Ok(None);
        };
        if file.is_directory() || file.size() > max_size {
            bail!("invalid payload entry: {name}");
        }
        let archive_name = file.name().to_owned();
        return Ok(Some(archive.read_file(&archive_name)?));
    }
    let mut archive =
        ZipArchive::new(source.open_reader()?).context("payload is not a readable ZIP archive")?;
    let mut entry = match archive.by_name(name) {
        Ok(entry) => entry,
        Err(zip::result::ZipError::FileNotFound) => return Ok(None),
        Err(error) => return Err(error.into()),
    };
    validate_utf8_name(entry.name_raw())?;
    let relative = validate_entry_name(entry.name())?;
    if relative != Path::new(name) || entry.is_dir() || entry.size() > max_size {
        bail!("invalid payload entry: {name}");
    }
    let mut contents = Vec::with_capacity(entry.size() as usize);
    std::io::copy(&mut entry, &mut contents)?;
    Ok(Some(contents))
}

fn is_seven_zip(source: &PayloadSource) -> Result<bool> {
    let mut signature = [0; 6];
    match source.open_reader()?.read_exact(&mut signature) {
        Ok(()) => Ok(signature == *b"7z\xBC\xAF\x27\x1C"),
        Err(error) if error.kind() == io::ErrorKind::UnexpectedEof => Ok(false),
        Err(error) => Err(error.into()),
    }
}

// 7z offsets are relative to the payload, even when it follows an EXE header.
struct SevenZipReader {
    file: File,
    offset: u64,
    length: u64,
    position: u64,
}

impl Read for SevenZipReader {
    fn read(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
        let available = (self.length - self.position).min(buffer.len() as u64) as usize;
        let count = self.file.read(&mut buffer[..available])?;
        self.position += count as u64;
        Ok(count)
    }
}

impl Seek for SevenZipReader {
    fn seek(&mut self, from: SeekFrom) -> io::Result<u64> {
        let position = match from {
            SeekFrom::Start(position) => Some(position),
            SeekFrom::End(delta) => self.length.checked_add_signed(delta),
            SeekFrom::Current(delta) => self.position.checked_add_signed(delta),
        }
        .filter(|position| *position <= self.length)
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "seek outside SFX payload"))?;
        self.file.seek(SeekFrom::Start(self.offset + position))?;
        self.position = position;
        Ok(position)
    }
}

fn open_seven_zip(source: &PayloadSource) -> Result<ArchiveReader<SevenZipReader>> {
    let (offset, length) = source.payload_range()?;
    let mut file = File::open(&source.path)?;
    file.seek(SeekFrom::Start(offset))?;
    let reader = SevenZipReader { file, offset, length, position: 0 };
    let mut archive = ArchiveReader::new(reader, Password::empty())
        .context("payload is not a readable 7z archive")?;
    archive.set_thread_count(2);
    Ok(archive)
}

fn validate_seven_zip_entry(entry: &ArchiveEntry) -> Result<PathBuf> {
    // Windows reparse points and Unix symlinks are never installation entries.
    let attributes = entry.windows_attributes();
    if entry.is_anti_item() || attributes & 0x400 != 0 || (attributes >> 16) & 0o170000 == 0o120000 {
        bail!("unsupported payload entry: {}", entry.name());
    }
    let path = validate_entry_name(entry.name())?;
    for component in path.components() {
        let name = component.as_os_str().to_string_lossy();
        let device = name.split('.').next().unwrap_or_default().trim_end().to_ascii_uppercase();
        if name.ends_with(['.', ' ']) || name.contains([':', '<', '>', '"', '|', '?', '*'])
            || name.chars().any(char::is_control)
            || matches!(device.as_str(), "CON" | "PRN" | "AUX" | "NUL")
            || device.strip_prefix("COM").or_else(|| device.strip_prefix("LPT"))
                .is_some_and(|suffix| matches!(suffix, "1" | "2" | "3" | "4" | "5" | "6" | "7" | "8" | "9" | "¹" | "²" | "³"))
        {
            bail!("unsafe Windows payload path: {}", entry.name());
        }
    }
    Ok(path)
}

fn seven_zip_names(archive: &ArchiveReader<SevenZipReader>) -> Result<Vec<String>> {
    let files = &archive.archive().files;
    let mut seen = HashSet::with_capacity(files.len());
    let mut names = Vec::with_capacity(files.len());
    for entry in files {
        let relative = validate_seven_zip_entry(entry)?;
        if !seen.insert(relative.to_string_lossy().to_lowercase()) {
            bail!("payload contains duplicate entry: {}", entry.name());
        }
        names.push(entry.name().replace('\\', "/"));
    }
    Ok(names)
}

fn extract_seven_zip(
    source: &PayloadSource,
    destination: &Path,
    progress: &mut dyn FnMut(usize, usize),
) -> Result<usize> {
    let mut archive = open_seven_zip(source)?;
    let total = seven_zip_names(&archive)?.len();
    let mut completed = 0;
    let mut extracted = 0;
    archive.for_each_entries(|entry, reader| {
        let output = destination.join(validate_seven_zip_entry(entry).map_err(io::Error::other)?);
        if let Some(parent) = output.parent() {
            ensure_safe_parent(destination, parent).map_err(io::Error::other)?;
            fs::create_dir_all(parent)?;
        }
        if fs::symlink_metadata(&output).is_ok_and(|metadata| metadata.file_type().is_symlink()) {
            return Err(io::Error::other(format!("refusing to overwrite symbolic link: {}", output.display())).into());
        }
        if entry.is_directory() {
            fs::create_dir_all(output)?;
        } else {
            let mut file = File::create(output)?;
            let bytes = io::copy(reader, &mut file)?;
            if bytes != entry.size() {
                return Err(io::Error::new(io::ErrorKind::UnexpectedEof, "truncated 7z entry").into());
            }
            file.flush()?;
            extracted += 1;
        }
        completed += 1;
        progress(completed, total);
        Ok(true)
    })?;
    Ok(extracted)
}

pub fn extract(source: &PayloadSource, destination: &Path) -> Result<usize> {
    let mut no_progress = |_: usize, _: usize| {};
    extract_with_progress(source, destination, &mut no_progress)
}

/// Extract a payload and report completed archive entries through `progress`.
///
/// The callback is deliberately entry based: it keeps the archive module
/// independent from the installer UI while still allowing a responsive
/// progress indicator during a large installation.
pub fn extract_with_progress(
    source: &PayloadSource,
    destination: &Path,
    progress: &mut dyn FnMut(usize, usize),
) -> Result<usize> {
    source.verify_hash()?;
    fs::create_dir_all(destination)
        .with_context(|| format!("create extraction directory: {}", destination.display()))?;
    if is_seven_zip(source)? {
        return extract_seven_zip(source, destination, progress);
    }
    let mut archive =
        ZipArchive::new(source.open_reader()?).context("payload is not a readable ZIP archive")?;
    let total_entries = archive.len();
    let mut extracted = 0;
    let mut seen = HashSet::with_capacity(archive.len());
    for index in 0..archive.len() {
        let mut entry = archive.by_index(index)?;
        validate_utf8_name(entry.name_raw())?;
        let relative = validate_entry_name(entry.name())?;
        if !seen.insert(relative.clone()) {
            bail!("payload contains duplicate entry: {}", entry.name());
        }
        let output = destination.join(relative);
        if entry.is_dir() {
            ensure_safe_parent(destination, output.parent().unwrap_or(destination))?;
            if fs::symlink_metadata(&output).is_ok_and(|metadata| metadata.file_type().is_symlink())
            {
                bail!("refusing to overwrite symbolic link: {}", output.display());
            }
            fs::create_dir_all(&output)?;
            progress(index + 1, total_entries);
            continue;
        }
        if entry
            .unix_mode()
            .is_some_and(|mode| mode & 0o170000 == 0o120000)
        {
            bail!(
                "symbolic links are not allowed in payload: {}",
                entry.name()
            );
        }
        if let Some(parent) = output.parent() {
            ensure_safe_parent(destination, parent)?;
            fs::create_dir_all(parent)?;
        }
        if fs::symlink_metadata(&output).is_ok_and(|metadata| metadata.file_type().is_symlink()) {
            bail!("refusing to overwrite symbolic link: {}", output.display());
        }
        let mut file = File::create(&output)
            .with_context(|| format!("create extracted file: {}", output.display()))?;
        std::io::copy(&mut entry, &mut file)?;
        file.flush()?;
        extracted += 1;
        progress(index + 1, total_entries);
    }
    Ok(extracted)
}

/// Extract through a sibling temporary directory and replace the destination
/// only after the complete ZIP has been verified. Existing `UserData` is
/// moved across the replacement when requested.
pub fn extract_atomic(
    source: &PayloadSource,
    destination: &Path,
    preserve_user_data: bool,
) -> Result<usize> {
    let mut no_progress = |_: usize, _: usize| {};
    extract_atomic_with_progress(source, destination, preserve_user_data, &mut no_progress)
}

pub fn extract_atomic_with_progress(
    source: &PayloadSource,
    destination: &Path,
    preserve_user_data: bool,
    progress: &mut dyn FnMut(usize, usize),
) -> Result<usize> {
    let parent = destination.parent().unwrap_or_else(|| Path::new("."));
    fs::create_dir_all(parent)?;
    let staging = tempfile::Builder::new()
        .prefix(".luna-install-")
        .tempdir_in(parent)
        .context("create installation staging directory")?;
    let count = extract_with_progress(source, staging.path(), progress)?;

    let backup = if destination.exists() {
        let backup = tempfile::Builder::new()
            .prefix(".luna-install-backup-")
            .tempdir_in(parent)?
            .keep();
        fs::remove_dir(&backup)?;
        fs::rename(destination, &backup)
            .with_context(|| format!("move existing installation to {}", backup.display()))?;
        Some(backup)
    } else {
        None
    };

    // Keep the original tree intact until the staged program is in place.
    // In particular, TempDir cleanup must never own the only copy of UserData.
    let mut activated = false;
    let result = (|| -> Result<()> {
        let old_data = backup.as_ref().map(|path| path.join("UserData"));
        let transfer = match old_data {
            Some(path) if preserve_user_data && path.try_exists()? => Some(path),
            _ => None,
        };
        if transfer.is_some() && staging.path().join("UserData").try_exists()? {
            fs::remove_dir_all(staging.path().join("UserData"))?;
        }
        fs::rename(staging.path(), destination)
            .with_context(|| format!("activate installation at {}", destination.display()))?;
        activated = true;
        if let Some(data) = transfer {
            fs::rename(data, destination.join("UserData")).context("restore portable UserData")?;
        }
        Ok(())
    })();
    if let Err(error) = result {
        if let Some(backup) = &backup {
            let rollback = (|| -> std::io::Result<()> {
                if activated {
                    fs::rename(destination, staging.path())?;
                }
                fs::rename(backup, destination)
            })();
            if let Err(reason) = rollback {
                return Err(error.context(format!(
                    "rollback failed ({reason}); recover the original installation from {}",
                    backup.display()
                )));
            }
        }
        return Err(error);
    }
    let _ = staging.keep();
    if let Some(backup) = backup {
        let _ = fs::remove_dir_all(backup);
    }
    Ok(count)
}

/// Create a deterministic ZIP payload from a directory.
///
/// The zip crate sets the UTF-8/EFS flag for names containing non-ASCII
/// characters. ASCII names are encoding-invariant, so they need no legacy
/// code-page interpretation. The resulting archive remains readable by
/// standard ZIP tools without a private metadata format.
pub fn create_zip(source: &Path, output: &Path) -> Result<usize> {
    create_zip_with_version(source, output, None)
}

pub fn create_zip_with_version(
    source: &Path,
    output: &Path,
    version: Option<crate::version::LauncherVersion>,
) -> Result<usize> {
    if !source.is_dir() {
        bail!("ZIP source is not a directory: {}", source.display());
    }
    if output.exists() && output.is_dir() {
        bail!("ZIP output is a directory: {}", output.display());
    }
    if let Some(parent) = output.parent() {
        fs::create_dir_all(parent)?;
    }
    let source = source.canonicalize()?;
    let mut paths = Vec::new();
    collect_entries(&source, &source, &mut paths)?;
    // Portable/system selection is installation state, not release content.
    // Never let a stale local marker make a freshly packaged release start in
    // the wrong data location.
    paths.retain(|(relative, _)| !is_runtime_state_marker(relative)
        && !relative.as_os_str().eq_ignore_ascii_case(crate::version::PACKAGE_ENTRY)
        && !relative.components().next().is_some_and(|part| part.as_os_str().eq_ignore_ascii_case("UserData")));
    paths.sort_by(|left, right| left.0.cmp(&right.0));

    // Collect before opening the output so an in-tree ZIP never archives itself.
    if output.try_exists()? {
        let previous = output.canonicalize()?;
        paths.retain(|(relative, _)| source.join(relative) != previous);
    }
    let parent = output.parent().filter(|p| !p.as_os_str().is_empty()).unwrap_or(Path::new("."));
    let mut staged = tempfile::NamedTempFile::new_in(parent)?;
    let mut writer = ZipWriter::new(staged.as_file_mut());
    let mut count = 0;
    for (relative, is_directory) in paths {
        let name = relative.to_string_lossy().replace('\\', "/");
        let name = if is_directory && !name.ends_with('/') {
            format!("{name}/")
        } else {
            name
        };
        let source_path = source.join(&relative);
        let options = SimpleFileOptions::default()
            .compression_method(CompressionMethod::Deflated)
            .large_file(!is_directory && fs::metadata(&source_path)?.len() > u32::MAX as u64);
        if is_directory {
            writer.add_directory(name, options)?;
        } else {
            writer.start_file(name, options)?;
            let mut file = File::open(source_path)?;
            std::io::copy(&mut file, &mut writer)?;
        }
        count += 1;
    }
    if let Some(version) = version {
        writer.start_file(crate::version::PACKAGE_ENTRY, SimpleFileOptions::default())?;
        writeln!(writer, "{version}")?;
        count += 1;
    }
    writer.finish()?;
    staged.persist(output).with_context(|| format!("publish ZIP output: {}", output.display()))?;
    Ok(count)
}

fn is_runtime_state_marker(path: &Path) -> bool {
    if path.components().count() != 1 {
        return false;
    }
    matches!(
        path.file_name().and_then(|name| name.to_str()),
        Some(".luna-use-system-data") | Some(".luna-data-dir") | Some("portable.txt") | Some("portable.txt.disabled")
        | Some(".luna-install.json") | Some(".luna-update.json") | Some(".luna-update.lock")
    )
}

fn collect_entries(
    root: &Path,
    directory: &Path,
    entries: &mut Vec<(PathBuf, bool)>,
) -> Result<()> {
    let mut children = fs::read_dir(directory)
        .with_context(|| format!("read ZIP source directory: {}", directory.display()))?
        .map(|entry| entry.map(|entry| entry.path()))
        .collect::<std::io::Result<Vec<_>>>()?;
    children.sort();
    for path in children {
        let metadata = fs::symlink_metadata(&path)?;
        let relative = path.strip_prefix(root)?.to_path_buf();
        if metadata.file_type().is_symlink() {
            let resolved = fs::canonicalize(&path)?;
            if !resolved.starts_with(root) || !fs::metadata(&resolved)?.is_file() {
                bail!(
                    "only internal file symbolic links are allowed in ZIP payload: {}",
                    path.display()
                );
            }
            // Materialize internal file links as regular files in the ZIP.
            entries.push((relative, false));
        } else if metadata.is_dir() {
            entries.push((relative.clone(), true));
            collect_entries(root, &path, entries)?;
        } else if metadata.is_file() {
            entries.push((relative, false));
        } else {
            bail!("unsupported ZIP source entry: {}", path.display());
        }
    }
    Ok(())
}

fn validate_entry_name(raw_name: &str) -> Result<PathBuf> {
    if raw_name.is_empty() || raw_name.contains('\0') {
        bail!("payload contains an empty entry name");
    }
    let normalized = raw_name.replace('\\', "/");
    let name = Path::new(&normalized);
    let mut clean = PathBuf::new();
    for component in name.components() {
        match component {
            Component::Normal(part) => clean.push(part),
            Component::CurDir => {}
            Component::ParentDir | Component::RootDir | Component::Prefix(_) => {
                bail!("unsafe payload path: {raw_name}");
            }
        }
    }
    if clean.as_os_str().is_empty() {
        bail!("payload contains an invalid entry name: {raw_name}");
    }
    Ok(clean)
}

fn validate_utf8_name(raw_name: &[u8]) -> Result<()> {
    std::str::from_utf8(raw_name).context("payload contains a non-UTF-8 filename")?;
    Ok(())
}

fn ensure_safe_parent(root: &Path, parent: &Path) -> Result<()> {
    let relative = parent.strip_prefix(root).unwrap_or(parent);
    let mut current = root.to_path_buf();
    for component in relative.components() {
        if let Component::Normal(part) = component {
            current.push(part);
            if fs::symlink_metadata(&current)
                .is_ok_and(|metadata| metadata.file_type().is_symlink())
            {
                bail!("refusing to traverse symbolic link: {}", current.display());
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use tempfile::tempdir;

    #[test]
    fn rejects_path_escape() {
        assert!(validate_entry_name("../escape.txt").is_err());
        assert!(validate_entry_name("C:/escape.txt").is_err());
        assert!(validate_entry_name("/escape.txt").is_err());
        assert!(validate_entry_name(r"..\escape.txt").is_err());
    }

    #[test]
    fn accepts_unicode_relative_path() {
        let path = validate_entry_name("资源/启动器.exe").unwrap();
        assert_eq!(path, PathBuf::from("资源/启动器.exe"));
    }

    #[test]
    fn rejects_non_utf8_filename_bytes() {
        assert!(validate_utf8_name(&[0xff, 0xfe]).is_err());
        assert!(validate_utf8_name("资源.txt".as_bytes()).is_ok());
    }

    #[test]
    fn creates_utf8_marked_zip_and_round_trips_unicode_names() {
        let directory = tempdir().unwrap();
        let source = directory.path().join("source");
        let output = directory.path().join("payload.zip");
        let destination = directory.path().join("destination");
        fs::create_dir_all(source.join("资源")).unwrap();
        fs::write(source.join("资源/启动器.txt"), "内容").unwrap();
        fs::write(source.join("ascii.txt"), "ascii").unwrap();
        fs::write(source.join(".luna-use-system-data"), "stale state").unwrap();
        fs::write(source.join(".luna-data-dir"), "private local path").unwrap();
        fs::write(source.join(".luna-install.json"), "private installation record").unwrap();
        fs::create_dir_all(source.join("UserData/instances")).unwrap();
        fs::write(source.join("UserData/instances/private.txt"), "private user data").unwrap();

        assert_eq!(create_zip(&source, &output).unwrap(), 3);
        let bytes = fs::read(&output).unwrap();
        assert!(
            bytes
                .windows(4)
                .any(|window| window == [0x50, 0x4b, 0x01, 0x02])
        );
        let payload = PayloadSource::from_path(&output).unwrap();
        assert!(
            list(&payload)
                .unwrap()
                .contains(&"资源/启动器.txt".to_owned())
        );
        let mut updates = Vec::new();
        assert_eq!(
            extract_with_progress(&payload, &destination, &mut |done, total| {
                updates.push((done, total));
            })
            .unwrap(),
            2
        );
        assert_eq!(updates.last().copied(), Some((3, 3)));
        assert_eq!(
            fs::read_to_string(destination.join("资源/启动器.txt")).unwrap(),
            "内容"
        );
        assert_eq!(
            read_optional_entry(&payload, "资源/启动器.txt", 128).unwrap().unwrap(),
            "内容".as_bytes()
        );
    }

    #[test]
    fn atomic_extract_preserves_user_data() {
        let directory = tempdir().unwrap();
        let source = directory.path().join("source");
        let output = directory.path().join("payload.zip");
        let destination = directory.path().join("destination");
        fs::create_dir_all(destination.join("UserData")).unwrap();
        fs::write(destination.join("UserData/keep.txt"), "keep").unwrap();
        fs::create_dir_all(&source).unwrap();
        fs::write(source.join("new.txt"), "new").unwrap();
        create_zip(&source, &output).unwrap();
        let payload = PayloadSource::from_path(&output).unwrap();

        extract_atomic(&payload, &destination, true).unwrap();
        assert_eq!(
            fs::read_to_string(destination.join("UserData/keep.txt")).unwrap(),
            "keep"
        );
        assert_eq!(
            fs::read_to_string(destination.join("new.txt")).unwrap(),
            "new"
        );
    }

    #[test]
    fn rejects_truncated_zip() {
        let directory = tempdir().unwrap();
        let source = directory.path().join("source");
        let output = directory.path().join("truncated.zip");
        fs::create_dir_all(&source).unwrap();
        fs::write(source.join("file.txt"), "contents").unwrap();
        create_zip(&source, &output).unwrap();
        let mut bytes = fs::read(&output).unwrap();
        bytes.truncate(bytes.len().saturating_sub(8));
        fs::write(&output, bytes).unwrap();

        let payload = PayloadSource::from_path(&output).unwrap();
        assert!(list(&payload).is_err());
    }
}
