// SPDX-License-Identifier: MPL-2.0
use std::{
    fs,
    io::{self, Read},
    path::{Path, PathBuf},
};
use tauri::{ipc::{InvokeBody, Request}, Manager};
#[cfg(not(target_os = "android"))]
use tauri_plugin_dialog::DialogExt;

#[derive(Clone, Copy, serde::Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum MediaKind {
    Backgrounds,
    Music,
}

impl MediaKind {
    fn folder(self) -> &'static str {
        match self {
            Self::Backgrounds => "backgrounds",
            Self::Music => "music",
        }
    }

    fn extensions(self) -> &'static [&'static str] {
        match self {
            Self::Backgrounds => &["png", "jpg", "jpeg", "webp", "gif", "bmp", "avif"],
            Self::Music => &["mp3", "ogg", "oga", "opus", "wav", "flac", "m4a", "aac", "webm"],
        }
    }

    fn limit(self) -> u64 {
        match self {
            Self::Backgrounds => 64 * 1024 * 1024,
            Self::Music => 256 * 1024 * 1024,
        }
    }

    fn accepts(self, name: &str) -> bool {
        !name.contains(['/', '\\', ':'])
            && Path::new(name).extension().and_then(|extension| extension.to_str())
                .is_some_and(|extension| self.extensions().contains(&extension.to_ascii_lowercase().as_str()))
    }
}

#[cfg(target_os = "android")]
fn root(app: &tauri::AppHandle) -> Result<PathBuf, String> {
    Ok(app.path().app_data_dir().map_err(|e| e.to_string())?.join("files/luna/webui/appearance"))
}

#[cfg(not(target_os = "android"))]
fn root(app: &tauri::AppHandle) -> Result<PathBuf, String> {
    let startup = app.state::<crate::startup::Startup>();
    let context = startup.launcher.as_ref().map_err(Clone::clone)?;
    Ok(context.data_root.join("webui").join("appearance"))
}

fn directory(app: &tauri::AppHandle, kind: MediaKind) -> Result<PathBuf, String> {
    let directory = root(app)?.join(kind.folder());
    fs::create_dir_all(&directory).map_err(|error| error.to_string())?;
    Ok(directory)
}

#[tauri::command]
pub fn appearance_media_root(app: tauri::AppHandle) -> Result<PathBuf, String> {
    for kind in [MediaKind::Backgrounds, MediaKind::Music] {
        app.asset_protocol_scope()
            .allow_directory(directory(&app, kind)?, false)
            .map_err(|error| error.to_string())?;
    }
    root(&app)
}

#[tauri::command]
pub async fn list_appearance_media(app: tauri::AppHandle, kind: MediaKind) -> Result<Vec<String>, String> {
    let mut names = Vec::new();
    for entry in fs::read_dir(directory(&app, kind)?).map_err(|error| error.to_string())? {
        let entry = entry.map_err(|error| error.to_string())?;
        let Ok(name) = entry.file_name().into_string() else { continue };
        if kind.accepts(&name) && entry.file_type().is_ok_and(|file_type| file_type.is_file()) {
            names.push(name);
        }
    }
    names.sort_by_cached_key(|name| name.to_lowercase());
    Ok(names)
}

fn save(directory: &Path, kind: MediaKind, name: &str, reader: impl Read) -> Result<String, String> {
    if !kind.accepts(name) {
        return Err(format!("Unsupported media file: {name}"));
    }
    let mut temp = tempfile::NamedTempFile::new_in(directory).map_err(|error| error.to_string())?;
    let length = io::copy(&mut reader.take(kind.limit() + 1), &mut temp).map_err(|error| error.to_string())?;
    if length == 0 || length > kind.limit() {
        return Err(format!("{name}: file size must be between 1 byte and {} MiB", kind.limit() / (1024 * 1024)));
    }
    let path = Path::new(name);
    let stem = path.file_stem().and_then(|value| value.to_str()).unwrap_or("media");
    let extension = path.extension().and_then(|value| value.to_str()).unwrap_or_default();
    for index in 1.. {
        let candidate = if index == 1 { name.to_owned() } else { format!("{stem} ({index}).{extension}") };
        match temp.persist_noclobber(directory.join(&candidate)) {
            Ok(_) => return Ok(candidate),
            Err(error) if error.error.kind() == io::ErrorKind::AlreadyExists => temp = error.file,
            Err(error) => return Err(error.error.to_string()),
        }
    }
    unreachable!()
}

#[cfg(not(target_os = "android"))]
#[tauri::command]
pub async fn import_appearance_media(app: tauri::AppHandle, window: tauri::WebviewWindow, kind: MediaKind) -> Result<Option<String>, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let Some(selection) = app.dialog().file()
            .set_parent(&window)
            .add_filter(kind.folder(), kind.extensions())
            .blocking_pick_file() else { return Ok(None) };
        let path = selection.into_path().map_err(|error| error.to_string())?;
        let name = path.file_name().and_then(|value| value.to_str()).ok_or("Invalid media filename")?;
        let file = fs::File::open(&path).map_err(|error| error.to_string())?;
        save(&directory(&app, kind)?, kind, name, file).map(Some)
    }).await.map_err(|error| error.to_string())?
}

#[tauri::command]
pub fn migrate_appearance_media(app: tauri::AppHandle, request: Request<'_>) -> Result<String, String> {
    let header = |key| request.headers().get(key).and_then(|value| value.to_str().ok()).ok_or("Missing media metadata");
    let kind = match header("x-luna-media-kind")? {
        "backgrounds" => MediaKind::Backgrounds,
        "music" => MediaKind::Music,
        _ => return Err("Invalid media kind".into()),
    };
    let name: String = serde_json::from_str(header("x-luna-media-name")?).map_err(|error| error.to_string())?;
    let InvokeBody::Raw(bytes) = request.body() else { return Err("Missing media data".into()) };
    let directory = directory(&app, kind)?;
    if kind.accepts(&name) {
        let path = directory.join(&name);
        if fs::symlink_metadata(&path).is_ok_and(|metadata| metadata.is_file() && metadata.len() == bytes.len() as u64)
            && fs::read(path).is_ok_and(|stored| stored == *bytes) {
            return Ok(name);
        }
    }
    save(&directory, kind, &name, bytes.as_slice())
}

#[tauri::command]
pub fn remove_appearance_media(app: tauri::AppHandle, kind: MediaKind, name: String) -> Result<(), String> {
    if !kind.accepts(&name) {
        return Err("Invalid media filename".into());
    }
    match fs::remove_file(directory(&app, kind)?.join(name)) {
        Ok(()) => Ok(()),
        Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(()),
        Err(error) => Err(error.to_string()),
    }
}
