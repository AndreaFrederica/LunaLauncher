// SPDX-License-Identifier: GPL-3.0-only
use anyhow::{Context, Result, bail, ensure};
use regex::Regex;
use std::{
    collections::{HashMap, HashSet},
    env, fs,
    path::{Path, PathBuf},
};
pub const VERSION: &str = match option_env!("LUNA_UPDATER_VERSION") {
    Some(s) => s,
    None => env!("CARGO_PKG_VERSION"),
};
#[cfg(windows)]
pub const LIB: &str = "Luna.Download.dll";
#[cfg(target_os = "linux")]
pub const LIB: &str = "libLuna.Download.so";
#[cfg(target_os = "macos")]
pub const LIB: &str = "libLuna.Download.dylib";
pub struct Config {
    pub bin: PathBuf,
    pub data: PathBuf,
    pub repo: String,
    pub current: String,
    pub entry: String,
    pub pid: Option<u32>,
    pub arch: &'static str,
    pub format: &'static str,
    pub manifest: String,
    pub neo: bool,
    pub zh: bool,
    flags: HashSet<String>,
    values: HashMap<String, String>,
    settings: HashMap<String, String>,
}
fn default_dir(root: &Path) -> Result<PathBuf> {
    for key in ["LUNALAUNCHER_DATA_DIR", "LUNA_LAUNCHER_DATA"] {
        if let Some(path) = env::var_os(key) {
            return Ok(path.into());
        }
    }
    let marker = root.join(".luna-data-dir");
    if marker.exists() {
        let path = PathBuf::from(fs::read_to_string(marker)?.trim());
        ensure!(path.is_absolute(), "Invalid .luna-data-dir");
        return Ok(path);
    }
    if !root.join(".luna-use-system-data").exists() {
        if root.join("UserData").is_dir() {
            return Ok(root.join("UserData"));
        }
        if root.join("portable.txt").exists() {
            return Ok(root.to_owned());
        }
    }
    Ok(dirs::data_dir()
        .context("Missing data directory")?
        .join("LunaLauncher"))
}
fn ini(file: &Path) -> Result<HashMap<String, String>> {
    let mut map = HashMap::new();
    if !file.exists() {
        return Ok(map);
    }
    let mut general = true;
    for line in fs::read_to_string(file)?
        .trim_start_matches('\u{feff}')
        .lines()
        .map(str::trim)
    {
        if line.starts_with('[') {
            general = line == "[General]";
            continue;
        }
        if general
            && !line.starts_with([';', '#'])
            && let Some((key, value)) = line.split_once('=')
        {
            let v = value.trim();
            let v = v
                .strip_prefix('"')
                .and_then(|s| s.strip_suffix('"'))
                .unwrap_or(v);
            map.insert(
                key.trim().to_owned(),
                v.replace("\\\"", "\"").replace("\\\\", "\\"),
            );
        }
    }
    Ok(map)
}
impl Config {
    pub fn has(&self, key: &str) -> bool {
        self.flags.contains(key) || self.values.contains_key(key)
    }
    pub fn value(&self, key: &str) -> &str {
        self.values.get(key).map_or("", String::as_str)
    }
    pub fn setting<'a>(&'a self, key: &str, default: &'a str) -> &'a str {
        self.settings
            .get(key)
            .or_else(|| {
                self.settings
                    .get(&key.replace("LunaDownload", "PclDownload"))
            })
            .map_or(default, String::as_str)
    }
    pub fn num(&self, key: &str, fallback: i32) -> i32 {
        self.setting(key, "").parse().unwrap_or(fallback)
    }
    pub fn interactive(&self) -> bool {
        ![
            "headless",
            "json-releases",
            "check-only",
            "list",
            "download-only",
        ]
        .iter()
        .any(|k| self.has(k))
    }
    pub fn parse() -> Result<Self> {
        let mut args = env::args().skip(1);
        let mut flags = HashSet::new();
        let mut values = HashMap::new();
        while let Some(arg) = args.next() {
            let key = match arg.as_str() {
                "-c" => "check-only",
                "-p" => "pre-release",
                "-l" => "list",
                "-d" => "dir",
                "-F" => "force",
                "-D" => "allow-downgrade",
                "-S" => "select-ui",
                "-V" => "prism-version",
                "-I" => "install-version",
                "-U" => "update-url",
                _ => arg.strip_prefix("--").context("Unknown updater argument")?,
            };
            match key {
                "dir" | "update-url" | "prism-version" | "install-version" | "asset"
                | "restart-entry" | "wait-pid" => {
                    values.insert(key.to_owned(), args.next().context("Missing option value")?);
                }
                "debug" | "headless" | "json-releases" | "list" | "check-only" | "pre-release"
                | "force" | "allow-downgrade" | "select-ui" | "download-only" => {
                    flags.insert(key.to_owned());
                }
                _ => bail!("Unknown argument --{key}"),
            }
        }
        let get = |key: &str, default: &str| {
            values
                .get(key)
                .cloned()
                .unwrap_or_else(|| default.to_owned())
        };
        let repo = get(
            "update-url",
            "https://github.com/AndreaFrederica/LunaLauncher",
        )
        .trim_end_matches('/')
        .to_owned();
        ensure!(
            Regex::new(r"^https://github\.com/[\w-]+/[\w-][\w.-]*$")?.is_match(&repo),
            "Expected a GitHub repository URL"
        );
        let pid = values
            .get("wait-pid")
            .map(|s| s.parse::<u32>())
            .transpose()?;
        ensure!(
            pid.is_none_or(|p| p > 0 && p <= i32::MAX as u32 && p != std::process::id()),
            "Invalid process ID"
        );
        let entry = get("restart-entry", "classic");
        ensure!(
            matches!(entry.as_str(), "neo" | "classic"),
            "Invalid restart entry"
        );
        let current = get("prism-version", VERSION);
        let bin = env::current_exe()?
            .parent()
            .context("Missing bin directory")?
            .to_owned();
        let arch = match env::consts::ARCH {
            "x86_64" => "x64",
            "aarch64" => "arm64",
            _ => bail!("Unsupported architecture"),
        };
        let neo = bin
            .join(format!("luna-neo-ui{}", env::consts::EXE_SUFFIX))
            .is_file();
        let (root, format, manifest) = match env::consts::OS {
            "windows" => (bin.clone(), "sfx", format!("windows-{arch}-update.json")),
            "macos" => (
                bin.ancestors()
                    .nth(2)
                    .context("Invalid app bundle")?
                    .to_owned(),
                "app-zip",
                format!("macos-{arch}-update.json"),
            ),
            _ => {
                ensure!(
                    env::var_os("FLATPAK_ID").is_none() && !Path::new("/.flatpak-info").exists(),
                    "Update this Flatpak through your software center."
                );
                let image = env::var_os("APPIMAGE").is_some_and(|p| Path::new(&p).is_file())
                    && env::var_os("APPDIR").is_some_and(|p| Path::new(&p).join("usr/bin") == bin);
                let root = bin.parent().context("Missing package root")?.to_owned();
                ensure!(
                    image
                        || root.join("../.luna-portable.json").is_file()
                        || flags
                            .iter()
                            .any(|f| matches!(f.as_str(), "list" | "json-releases" | "check-only")),
                    "System packages must be updated by their package manager."
                );
                if image {
                    (
                        root,
                        "appimage",
                        format!("linux-{arch}-appimage-update.json"),
                    )
                } else {
                    (
                        root,
                        "portable-tar",
                        format!("linux-{arch}-portable-update.json"),
                    )
                }
            }
        };
        let data = std::path::absolute(match values.get("dir") {
            Some(s) => PathBuf::from(s),
            None => default_dir(&root)?,
        })?;
        let settings = ini(&data.join("lunalauncher.cfg"))?;
        let zh = settings
            .get("Language")
            .cloned()
            .filter(|v| !v.is_empty())
            .or_else(sys_locale::get_locale)
            .is_some_and(|s| s.to_ascii_lowercase().starts_with("zh"));
        Ok(Self {
            bin,
            data,
            repo,
            current,
            entry,
            pid,
            arch,
            format,
            manifest,
            neo,
            zh,
            flags,
            values,
            settings,
        })
    }
}
