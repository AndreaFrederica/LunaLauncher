// SPDX-License-Identifier: GPL-3.0-only
use crate::{Session, config::Config, native::Engine};
use anyhow::{Context, Result, bail, ensure};
use regex::Regex;
use serde_json::{Value, json};
use std::{cmp::Ordering, collections::HashSet, sync::LazyLock, thread};

pub fn normalize(s: &str) -> &str {
    s.trim_start_matches(['v', 'V'])
}
pub fn compare(a: &str, b: &str) -> Ordering {
    static PARTS: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"\d+|[a-zA-Z]+").unwrap());
    let parts = |v: &str| {
        PARTS
            .find_iter(normalize(v))
            .map(|m| m.as_str().to_ascii_lowercase())
            .collect::<Vec<_>>()
    };
    let (a, b) = (parts(a), parts(b));
    for (i, (x, y)) in a.iter().zip(&b).enumerate() {
        if x == y {
            continue;
        }
        if i == 4 && a[3].len() == 8 && b[3].len() == 8 && (x == "alpha" || y == "alpha") {
            return (x == "alpha").cmp(&(y == "alpha"));
        }
        let order = match (x.parse::<u64>(), y.parse::<u64>()) {
            (Ok(m), Ok(n)) => m.cmp(&n),
            _ => x.cmp(y),
        };
        if order != Ordering::Equal {
            return order;
        }
    }
    if a.len().min(b.len()) == 3
        && a.len() != b.len()
        && a.get(3)
            .or(b.get(3))
            .is_some_and(|s| s.starts_with(|c: char| c.is_ascii_alphabetic()))
    {
        return b.len().cmp(&a.len());
    }
    a.len().cmp(&b.len())
}
fn safe(name: &str) -> bool {
    name.len() <= 160
        && name
            .as_bytes()
            .first()
            .is_some_and(u8::is_ascii_alphanumeric)
        && !name.contains("..")
        && name
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"._+-".contains(&b))
}
fn plain(html: &str) -> String {
    static TAG: LazyLock<Regex> = LazyLock::new(|| Regex::new("<[^>]*>").unwrap());
    static BREAK: LazyLock<Regex> =
        LazyLock::new(|| Regex::new(r"<(?:br\s*/?|/p|/li|/h\d)>").unwrap());
    TAG.replace_all(&BREAK.replace_all(html, "\n"), "")
        .trim()
        .replace("&lt;", "<")
        .replace("&gt;", ">")
        .replace("&quot;", "\"")
        .replace("&#39;", "'")
        .replace("&#x27;", "'")
        .replace("&amp;", "&")
}
#[derive(Default)]
pub struct Release {
    pub tag: String,
    pub name: String,
    pub time: String,
    pub notes: String,
    pub preview: bool,
    pub manifest: Value,
    pub asset: String,
    pub hash: String,
    pub size: u64,
    pub version: String,
}
impl Release {
    pub fn url(&self, c: &Config) -> String {
        format!(
            "{}/releases/download/{}/{}",
            c.repo,
            self.tag,
            self.asset.replace('+', "%2B")
        )
    }
    pub fn describe(&self, c: &Config) -> Value {
        json!({"versionTag":self.tag,"name":self.name,"publishedAt":self.time,"notes":self.notes,"prerelease":self.preview,"assets":[{"name":self.asset,"size":self.size,"url":self.url(c)}]})
    }
    pub fn allowed(&self, c: &Config) -> bool {
        match compare(&self.version, &c.current) {
            Ordering::Greater => true,
            Ordering::Equal if c.has("force") => true,
            _ => c.has("allow-downgrade"),
        }
    }
    fn attach(&mut self, c: &Config, body: &str) -> Result<bool> {
        let m: Value = serde_json::from_str(body)?;
        let version = m["version"].as_str().unwrap_or_default();
        ensure!(
            m["schemaVersion"] == 1
                && m["protocol"] == 1
                && Regex::new(r"^v?[0-9]+\.[0-9]+\.[0-9]+(?:[-+][A-Za-z0-9.-]+)?$")?
                    .is_match(version),
            "Unsupported release manifest for {}",
            self.tag
        );
        for item in m["artifacts"].as_array().context("Missing artifacts")? {
            let name = item["asset"].as_str().unwrap_or_default();
            let hash = item["sha256"].as_str().unwrap_or_default();
            let size = item["size"].as_u64().unwrap_or(0);
            if item["platform"] != std::env::consts::OS
                || item["architecture"] != c.arch
                || (c.neo && item["neoUi"] != true)
                || !safe(name)
                || size == 0
                || hash.len() != 64
                || !hash.bytes().all(|b| b.is_ascii_hexdigit())
            {
                continue;
            }
            let compatible = match c.format {
                "sfx" => name.starts_with("LunaLauncher-Windows-") && name.ends_with("-Setup.exe"),
                "app-zip" => {
                    item["format"] == c.format
                        && name.starts_with("LunaLauncher-macOS-")
                        && name.ends_with(".zip")
                }
                "appimage" => {
                    item["format"] == c.format
                        && name.starts_with("LunaLauncher-Linux-")
                        && name.ends_with(".AppImage")
                }
                _ => {
                    item["format"] == c.format
                        && name.starts_with("LunaLauncher-Linux-")
                        && name.ends_with("-portable.tar.gz")
                        && item["unpackedSize"].as_u64().unwrap_or(0) > 0
                        && item["libc"] == "glibc"
                        && glibc_ok(item["minGlibc"].as_str().unwrap_or_default())
                }
            };
            if !compatible {
                continue;
            }
            ensure!(self.asset.is_empty(), "Ambiguous package for {}", self.tag);
            self.asset = name.into();
            self.size = size;
            self.hash = hash.to_ascii_lowercase();
        }
        self.version = version.into();
        self.manifest = m;
        Ok(!self.asset.is_empty())
    }
}
fn glibc_ok(min: &str) -> bool {
    static HOST: LazyLock<String> = LazyLock::new(|| {
        std::process::Command::new("/usr/bin/getconf")
            .arg("GNU_LIBC_VERSION")
            .output()
            .ok()
            .map(|out| {
                String::from_utf8_lossy(&out.stdout)
                    .trim()
                    .trim_start_matches("glibc ")
                    .to_owned()
            })
            .unwrap_or_default()
    });
    !min.is_empty() && !HOST.is_empty() && compare(&HOST, min) != Ordering::Less
}
pub struct Catalog<'a> {
    pub cfg: &'a Config,
    pub engine: &'a Engine,
    pub session: &'a Session,
}
impl Catalog<'_> {
    fn get(&self, url: &str, limit: usize) -> Result<Option<String>> {
        let (meta, text) = self.engine.get(url, limit, true, &self.session.cancel)?;
        match meta["status"].as_u64() {
            Some(200) => Ok(Some(text)),
            Some(404) => Ok(None),
            _ => bail!("GitHub Web returned HTTP {}", meta["status"]),
        }
    }
    fn page(&self, n: usize) -> Result<(Vec<Release>, bool)> {
        let mut url = format!("{}/releases", self.cfg.repo);
        if n > 1 {
            url += &format!("?page={n}")
        }
        let html = self
            .get(&url, 8 * 1024 * 1024)?
            .context("GitHub Releases unavailable")?;
        let sections =
            Regex::new(r#"(?s)<section\b[^>]*\bid="release-([^"]+)"[^>]*>(.*?)</section>"#)?;
        let time = Regex::new(r#"<relative-time[^>]*datetime="([^"]+)""#)?;
        let mut rows = Vec::new();
        for section in sections.captures_iter(&html) {
            let tag = &section[1];
            if !safe(tag) {
                continue;
            }
            let (head, body) = section[2]
                .split_once("data-test-selector=\"body-content\"")
                .unwrap_or((&section[2], ""));
            let prefix = format!(
                "href=\"{}/releases/tag/{tag}\"",
                self.cfg.repo.trim_start_matches("https://github.com")
            );
            let Some((_, anchor)) = head.split_once(&prefix) else {
                continue;
            };
            let name = plain(
                anchor
                    .split_once('>')
                    .map_or("", |(_, s)| s.split("</a>").next().unwrap_or_default()),
            )
            .split_whitespace()
            .collect::<Vec<_>>()
            .join(" ");
            rows.push(Release {
                tag: tag.into(),
                name: if name.is_empty() { tag.into() } else { name },
                time: time
                    .captures(head)
                    .map(|m| m[1].to_owned())
                    .unwrap_or_default(),
                notes: plain(
                    body.split_once('>')
                        .map_or("", |(_, s)| s.split("</div>").next().unwrap_or_default()),
                ),
                preview: head.contains(">Pre-release</span>"),
                ..Default::default()
            });
        }
        ensure!(!rows.is_empty(), "Cannot recognize GitHub Releases page");
        Ok((
            rows,
            html.contains("rel=\"next\"") && html.contains(&format!("/releases?page={}\"", n + 1)),
        ))
    }
    fn manifest(&self, tag: &str) -> Result<Option<String>> {
        self.get(
            &format!(
                "{}/releases/download/{tag}/{}",
                self.cfg.repo, self.cfg.manifest
            ),
            65536,
        )
    }
    fn latest(&self) -> Result<Option<Release>> {
        let c = self.cfg;
        let url = format!("{}/releases/latest/download/{}", c.repo, c.manifest);
        let (meta, _) = self.engine.get(&url, 65536, false, &self.session.cancel)?;
        if meta["status"] == 404 {
            return Ok(None);
        }
        let location = meta["headers"]
            .as_object()
            .and_then(|h| h.iter().find(|(k, _)| k.eq_ignore_ascii_case("location")))
            .and_then(|(_, v)| v.as_str());
        let Some(tag) = location
            .and_then(|s| s.strip_prefix(&format!("{}/releases/download/", c.repo)))
            .and_then(|s| s.strip_suffix(&format!("/{}", c.manifest)))
            .filter(|s| safe(s))
        else {
            return Ok(None);
        };
        let Some(body) = self.manifest(tag)? else {
            return Ok(None);
        };
        let mut r = Release {
            tag: tag.into(),
            name: tag.into(),
            ..Default::default()
        };
        if !r.attach(c, &body)? {
            return Ok(None);
        }
        if r.allowed(c)
            && let Ok((rows, _)) = self.page(1)
            && let Some(row) = rows.into_iter().find(|v| v.tag == tag)
        {
            r.name = row.name;
            r.notes = row.notes;
            r.time = row.time;
        }
        Ok(Some(r))
    }
    pub fn read(&self) -> Result<Vec<Release>> {
        let c = self.cfg;
        let history = c.has("json-releases") || c.has("select-ui") || c.has("list");
        let target = c.value("install-version");
        if !history
            && target.is_empty()
            && !c.has("pre-release")
            && let Some(latest) = self.latest()?
        {
            return Ok(vec![latest]);
        }
        let mut seen = HashSet::new();
        let mut found = Vec::new();
        for n in 1..=100 {
            let (mut rows, next) = self.page(n)?;
            rows.retain(|r| {
                seen.insert(r.tag.clone())
                    && (!r.preview || c.has("pre-release"))
                    && (target.is_empty() || normalize(target) == normalize(&r.tag))
            });
            if c.has("list") {
                found.extend(rows)
            } else {
                for batch in rows.chunks_mut(4) {
                    let results = thread::scope(|scope| {
                        batch
                            .iter()
                            .map(|r| scope.spawn(|| self.manifest(&r.tag)))
                            .collect::<Vec<_>>()
                            .into_iter()
                            .map(|t| {
                                t.join()
                                    .map_err(|_| anyhow::anyhow!("Manifest thread failed"))?
                            })
                            .collect::<Result<Vec<_>>>()
                    })?;
                    for (row, data) in batch.iter_mut().zip(results) {
                        if let Some(body) = data
                            && row.attach(c, &body)?
                        {
                            found.push(std::mem::take(row))
                        }
                    }
                }
            }
            if !next || (!history && !found.is_empty()) {
                break;
            }
        }
        ensure!(
            !found.is_empty(),
            "No compatible release for this platform and channel"
        );
        Ok(found)
    }
}
#[test]
fn dated_versions() {
    assert!(compare("v12.0.0-20260101alpha2", "12.0.0-20260101r3").is_gt());
    assert!(compare("12.0.0-20260101r12", "12.0.0-20260101r3").is_gt());
    assert!(compare("12.0.0", "12.0.0-alpha1").is_gt());
    assert!(!safe("../Setup.exe"));
}
