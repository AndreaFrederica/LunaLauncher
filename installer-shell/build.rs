use std::collections::BTreeMap;
use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

const DEFAULT_TRANSLATIONS_URL: &str = "https://i18n.sirrus.cc/installer";

fn main() {
    println!("cargo:rerun-if-changed=resources/luna-installer-shell.rc");
    println!("cargo:rerun-if-changed=resources/lunalauncher.ico");
    println!("cargo:rerun-if-changed=resources/uninstall.ico");
    println!("cargo:rerun-if-changed=../meson.build");
    println!("cargo:rerun-if-env-changed=LUNA_INSTALLER_TRANSLATIONS_DIR");
    println!("cargo:rerun-if-env-changed=LUNA_INSTALLER_TRANSLATIONS_URL");
    println!("cargo:rerun-if-env-changed=LUNA_INSTALLER_TRANSLATIONS_OFFLINE");

    let version = fs::read_to_string("../meson.build")
        .ok()
        .and_then(|contents| {
            contents
                .split_once("version: '")
                .and_then(|(_, rest)| rest.split_once('\''))
                .map(|(version, _)| version.to_owned())
        })
        .unwrap_or_else(|| "0.1.0".to_owned());
    println!("cargo:rustc-env=LUNA_LAUNCHER_VERSION={version}");

    generate_translations();

    embed_resource::compile("resources/luna-installer-shell.rc", embed_resource::NONE)
        .manifest_optional()
        .unwrap();
}

fn generate_translations() {
    let out_dir = PathBuf::from(env::var("OUT_DIR").expect("OUT_DIR not set"));
    let dest = out_dir.join("installer_i18n.rs");

    let locales = load_translations();
    let mut code = String::from(
        "pub(crate) struct BundledLocale {\n\
         \x20   pub code: &'static str,\n\
         \x20   pub entries: &'static [(&'static str, &'static str)],\n\
         }\n\n\
         pub(crate) const BUNDLED_LOCALES: &[BundledLocale] = &[\n",
    );

    for (locale, entries) in &locales {
        if entries.is_empty() {
            continue;
        }
        code.push_str("    BundledLocale {\n");
        code.push_str(&format!("        code: {:?},\n", locale));
        code.push_str("        entries: &[\n");
        for (key, value) in entries {
            code.push_str(&format!("            ({:?}, {:?}),\n", key, value));
        }
        code.push_str("        ],\n");
        code.push_str("    },\n");
    }
    code.push_str("];\n");

    fs::write(&dest, code).expect("failed to write generated installer_i18n.rs");
}

fn load_translations() -> BTreeMap<String, BTreeMap<String, String>> {
    if let Ok(dir) = env::var("LUNA_INSTALLER_TRANSLATIONS_DIR") {
        let dir_path = PathBuf::from(&dir);
        println!("cargo:rerun-if-changed={}", dir_path.display());
        match load_from_dir(&dir_path) {
            Ok(locales) => return locales,
            Err(err) => {
                println!(
                    "cargo:warning=Failed to load installer translations from {}: {err}",
                    dir_path.display()
                );
                return BTreeMap::new();
            }
        }
    }

    if env::var("LUNA_INSTALLER_TRANSLATIONS_OFFLINE")
        .map(|v| matches!(v.as_str(), "1" | "true" | "TRUE" | "yes"))
        .unwrap_or(false)
    {
        return BTreeMap::new();
    }

    let base_url = env::var("LUNA_INSTALLER_TRANSLATIONS_URL")
        .ok()
        .filter(|s| !s.trim().is_empty())
        .unwrap_or_else(|| DEFAULT_TRANSLATIONS_URL.to_owned());

    match load_from_url(base_url.trim_end_matches('/')) {
        Ok(locales) => locales,
        Err(err) => {
            println!(
                "cargo:warning=Failed to fetch installer translations from {base_url} (using built-in fallback): {err}"
            );
            BTreeMap::new()
        }
    }
}

fn load_from_dir(dir: &Path) -> Result<BTreeMap<String, BTreeMap<String, String>>, String> {
    let mut locales = BTreeMap::new();
    let entries = fs::read_dir(dir).map_err(|e| e.to_string())?;
    for entry in entries {
        let path = entry.map_err(|e| e.to_string())?.path();
        if path.extension().and_then(|e| e.to_str()) != Some("json") {
            continue;
        }
        let Some(stem) = path.file_stem().and_then(|s| s.to_str()) else {
            continue;
        };
        if stem == "index" {
            continue;
        }
        println!("cargo:rerun-if-changed={}", path.display());
        let raw = fs::read_to_string(&path).map_err(|e| format!("{}: {e}", path.display()))?;
        let parsed = parse_locale_json(&raw).map_err(|e| format!("{}: {e}", path.display()))?;
        if !parsed.is_empty() {
            locales.insert(stem.to_owned(), parsed);
        }
    }
    Ok(locales)
}

fn load_from_url(base_url: &str) -> Result<BTreeMap<String, BTreeMap<String, String>>, String> {
    let index_raw = fetch_url(&format!("{base_url}/index.json"))?;
    let index: serde_json::Value =
        serde_json::from_str(&index_raw).map_err(|e| format!("invalid index.json: {e}"))?;
    let languages = index
        .get("languages")
        .and_then(|v| v.as_object())
        .ok_or_else(|| "missing languages object in index.json".to_owned())?;

    let mut locales = BTreeMap::new();
    for (locale, meta) in languages {
        let translated = meta.get("translated").and_then(|v| v.as_u64()).unwrap_or(0);
        if translated == 0 {
            continue;
        }
        let file = meta
            .get("file")
            .and_then(|v| v.as_str())
            .unwrap_or("");
        if file.is_empty() || file.contains('/') || file.contains('\\') || file.contains("..") {
            continue;
        }
        let raw = fetch_url(&format!("{base_url}/{file}"))?;
        let parsed = parse_locale_json(&raw).map_err(|e| format!("{file}: {e}"))?;
        if !parsed.is_empty() {
            locales.insert(locale.clone(), parsed);
        }
    }
    Ok(locales)
}

fn fetch_url(url: &str) -> Result<String, String> {
    let curl = if cfg!(windows) { "curl.exe" } else { "curl" };
    let output = Command::new(curl)
        .args([
            "--fail",
            "--silent",
            "--show-error",
            "--location",
            "--connect-timeout",
            "5",
            "--max-time",
            "10",
            url,
        ])
        .output()
        .map_err(|e| format!("failed to run {curl}: {e}"))?;
    if !output.status.success() {
        let stderr = String::from_utf8_lossy(&output.stderr);
        return Err(format!("HTTP fetch failed for {url}: {}", stderr.trim()));
    }
    String::from_utf8(output.stdout).map_err(|e| format!("invalid UTF-8 from {url}: {e}"))
}

fn parse_locale_json(raw: &str) -> Result<BTreeMap<String, String>, String> {
    let value: serde_json::Value = serde_json::from_str(raw).map_err(|e| e.to_string())?;
    let obj = value
        .as_object()
        .ok_or_else(|| "expected JSON object".to_owned())?;
    let mut entries = BTreeMap::new();
    for (k, v) in obj {
        if let Some(s) = v.as_str() {
            if !s.trim().is_empty() {
                entries.insert(k.clone(), s.to_owned());
            }
        }
    }
    Ok(entries)
}
