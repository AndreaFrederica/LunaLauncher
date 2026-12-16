use std::{
    fmt,
    io::Read,
    path::Path,
    process::{Command, Stdio},
    thread,
    time::{Duration, Instant},
};

use crate::{archive, sfx::PayloadSource};
use anyhow::{Context, Result, bail};

pub const PACKAGE_ENTRY: &str = ".luna-package-version";

/// Read the small version entry without unpacking or running the payload.
/// The entry is stored separately from the solid installation files.
pub fn package_version(source: &PayloadSource) -> Result<Option<LauncherVersion>> {
    let Some(bytes) = archive::read_optional_entry(source, PACKAGE_ENTRY, 128)? else {
        return Ok(None);
    };
    let text = std::str::from_utf8(&bytes)?;
    LauncherVersion::parse(text.trim())
        .map(Some)
        .context("invalid launcher package version")
}

/// Luna releases use MAJOR.MINOR.PATCH[-YYYYMMDDrN]. The optional channel
/// appended to the display version is irrelevant to Windows upgrade ordering.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub struct LauncherVersion {
    number: [u32; 3],
    date: u32,
    alpha: u32,
    revision: u32,
}

impl LauncherVersion {
    pub fn parse(value: &str) -> Option<Self> {
        let (number, suffix) = value.split_once('-').unwrap_or((value, ""));
        let mut parts = number.split('.');
        let number = [
            decimal(parts.next()?)?,
            decimal(parts.next()?)?,
            decimal(parts.next()?)?,
        ];
        if parts.next().is_some() {
            return None;
        }
        let mut alpha = 0;
        let (date, revision) = if suffix.is_empty() {
            (0, 0)
        } else {
            let build = suffix.split('-').next()?;
            let (date, revision) = if let Some((date, tail)) = build.split_once("alpha") {
                let (channel, rev) = tail.split_once('r').unwrap_or((tail, "0"));
                alpha = decimal(channel)?;
                if alpha == 0 { return None; }
                decimal(rev)?;
                (date, rev)
            } else {
                build.split_once('r').unwrap_or((build, "0"))
            };
            if date.len() != 8 {
                return None;
            }
            // Diagnostic/channel labels may follow the numeric revision directly,
            // e.g. `20261215rdiag1` or `20261215r12beta`. They do not affect
            // Windows upgrade ordering, so retain only the leading revision digits.
            let digits = revision.bytes().take_while(u8::is_ascii_digit).count();
            let (revision_number, channel) = revision.split_at(digits);
            if !channel.bytes().all(|byte| byte.is_ascii_alphanumeric()) {
                return None;
            }
            let revision_number = if revision_number.is_empty() {
                0
            } else {
                decimal(revision_number)?
            };
            (decimal(date)?, revision_number)
        };
        Some(Self {
            number,
            date,
            alpha,
            revision,
        })
    }
}

fn decimal(value: &str) -> Option<u32> {
    if !value.bytes().all(|byte| byte.is_ascii_digit()) {
        return None;
    }
    value.parse().ok()
}

impl fmt::Display for LauncherVersion {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        let [major, minor, patch] = self.number;
        write!(formatter, "{major}.{minor}.{patch}")?;
        if self.date != 0 {
            write!(formatter, "-{:08}", self.date)?;
        }
        if self.alpha != 0 {
            write!(formatter, "alpha{}", self.alpha)?;
        }
        if self.revision != 0 || self.alpha != 0 {
            write!(formatter, "r{}", self.revision)?;
        }
        Ok(())
    }
}

// An installed launcher may be missing its executable or a runtime DLL.
// Only permit the fallback with a local installation manifest and version marker.
pub fn recorded_version(dir: &Path) -> Option<LauncherVersion> {
    let record = crate::config::load_install(dir).ok()??;
    if !record
        .installed_entries
        .iter()
        .any(|s| s == "lunalauncher.exe")
    {
        return None;
    }
    LauncherVersion::parse(
        std::fs::read_to_string(dir.join(PACKAGE_ENTRY))
            .ok()?
            .trim(),
    )
}

pub fn version_before_repair(dir: &Path) -> Result<LauncherVersion> {
    probe_launcher(&dir.join("lunalauncher.exe")).or_else(|e| recorded_version(dir).ok_or(e))
}

pub fn probe_launcher(executable: &Path) -> Result<LauncherVersion> {
    let executable = executable
        .canonicalize()
        .context("locate launcher to check its version")?;
    let mut command = Command::new(&executable);
    command
        .arg("--version")
        .current_dir(
            executable
                .parent()
                .context("launcher has no installation directory")?,
        )
        .env("QT_QPA_PLATFORM", "offscreen")
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        command.creation_flags(windows_sys::Win32::System::Threading::CREATE_NO_WINDOW);
    }
    let mut child = command.spawn().context("run lunalauncher.exe --version")?;
    let deadline = Instant::now() + Duration::from_secs(15);
    loop {
        if let Some(status) = child.try_wait()? {
            if !status.success() {
                bail!("launcher version check failed ({status})");
            }
            break;
        }
        if Instant::now() >= deadline {
            let _ = child.kill();
            let _ = child.wait();
            bail!("launcher version check timed out");
        }
        thread::sleep(Duration::from_millis(50));
    }
    let mut output = String::new();
    child
        .stdout
        .take()
        .unwrap()
        .take(4096)
        .read_to_string(&mut output)?;
    output
        .lines()
        .find_map(|line| LauncherVersion::parse(line.strip_prefix("LunaLauncher ")?.trim()))
        .context("launcher did not report a recognized LunaLauncher version")
}

#[cfg(test)]
mod tests {
    use super::LauncherVersion;

    #[test]
    fn compares_release_dates_and_numeric_revisions_without_display_channels() {
        let version = |value| LauncherVersion::parse(value).unwrap();
        assert!(version("12.0.0-20261216alpha4r0") > version("12.0.0-20261216r23"));
        assert_eq!(version("12.0.0-20261216alpha4"), version("12.0.0-20261216alpha4r0"));
        assert!(version("12.0.0-20261216alpha10") > version("12.0.0-20261216alpha4r99"));
        assert!(version("11.0.2-20261119r10") > version("11.0.2-20261119r2"));
        assert!(version("11.0.2-20261120") > version("11.0.2-20261119r10"));
        assert!(version("11.0.3") > version("11.0.2-20261120"));
        assert_eq!(
            version("11.0.2-20261120-meson").to_string(),
            "11.0.2-20261120"
        );
        assert!(LauncherVersion::parse("11.0.2.0").is_none());
    }
}

#[cfg(test)]
#[test]
fn repair_missing_binary_requires_install_record_and_marker() {
    let dir = tempfile::tempdir().unwrap();
    let path = dir.path();
    std::fs::write(path.join(PACKAGE_ENTRY), "12.0.0-20261215r9").unwrap();
    assert!(version_before_repair(path).is_err());
    std::fs::write(
        path.join(crate::config::INSTALL_RECORD),
        r#"{"install_dir":".","installed_entries":["lunalauncher.exe"]}"#,
    )
    .unwrap();
    assert_eq!(
        version_before_repair(path).unwrap().to_string(),
        "12.0.0-20261215r9"
    );
}
