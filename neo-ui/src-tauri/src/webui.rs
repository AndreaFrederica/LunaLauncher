// SPDX-License-Identifier: MPL-2.0
use serde::{Deserialize, Serialize};
use std::{
    fs,
    io::Write,
    path::{Component, Path, PathBuf},
    sync::Mutex,
};
use tauri::{Manager, State};

#[derive(Clone, Deserialize, Default)]
#[serde(rename_all = "camelCase")]
struct Manifest {
    name: Option<String>,
    version: Option<String>,
    description: Option<String>,
    api_version: Option<u32>,
    native_frame: Option<bool>,
}

#[derive(Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Entry {
    pub id: String,
    pub name: String,
    version: String,
    description: String,
    source: String,
    pub path: Option<PathBuf>,
    pub error: Option<String>,
    pub native_frame: bool,
}

#[derive(Clone, Serialize)]
pub struct Root {
    source: String,
    path: PathBuf,
}

#[derive(Clone, Serialize, Deserialize, PartialEq, Debug)]
#[serde(rename_all = "camelCase", default, deny_unknown_fields)]
pub struct Settings {
    remember_last_ui: bool,
    startup_ui: String,
    scan_install_directory: bool,
    scan_data_directory: bool,
    additional_directories: Vec<PathBuf>,
    show_manager_on_start: bool,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            remember_last_ui: true,
            startup_ui: "builtin".into(),
            scan_install_directory: true,
            scan_data_directory: true,
            additional_directories: Vec::new(),
            show_manager_on_start: false,
        }
    }
}

#[derive(Serialize, Deserialize)]
#[serde(default)]
struct Preference {
    selected: String,
    settings: Settings,
}

impl Default for Preference {
    fn default() -> Self {
        Self {
            selected: "builtin".into(),
            settings: Settings::default(),
        }
    }
}

fn directory_key(path: &Path) -> String {
    let key = path.to_string_lossy().replace('\\', "/");
    let key = key.trim_end_matches('/');
    if cfg!(windows) {
        key.to_lowercase()
    } else {
        key.into()
    }
}

fn roots_for(base: &[Root], settings: &Settings) -> Vec<Root> {
    let mut roots: Vec<_> = base
        .iter()
        .filter(|root| match root.source.as_str() {
            "install" => settings.scan_install_directory,
            "data" => settings.scan_data_directory,
            _ => false,
        })
        .cloned()
        .collect();
    for path in &settings.additional_directories {
        if roots
            .iter()
            .any(|root| directory_key(&root.path) == directory_key(path))
        {
            continue;
        }
        roots.push(Root {
            // The path-derived ID is stable when directories are reordered.
            source: format!(
                "custom:{}",
                percent_encoding::utf8_percent_encode(
                    &directory_key(path),
                    percent_encoding::NON_ALPHANUMERIC
                )
            ),
            path: path.clone(),
        });
    }
    roots
}

fn validate_settings(settings: &Settings) -> Result<(), String> {
    if settings.startup_ui.is_empty() || settings.startup_ui.len() > 16384 {
        return Err("webui.error.invalid_startup_id".into());
    }
    if settings.additional_directories.len() > 16 {
        return Err("webui.error.too_many_directories".into());
    }
    for path in &settings.additional_directories {
        if !path.is_absolute() || path.components().any(|c| matches!(c, Component::ParentDir)) {
            return Err("webui.error.absolute_directory".into());
        }
        if path.to_string_lossy().len() > 4096 || path.to_string_lossy().contains('\0') {
            return Err("webui.error.invalid_directory".into());
        }
        if path.exists() && !path.is_dir() {
            return Err(format!("webui.error.not_directory|{}", path.display()));
        }
    }
    Ok(())
}

fn merge_settings(current: &Settings, patch: serde_json::Value) -> Result<Settings, String> {
    let patch = patch.as_object().ok_or("webui.error.patch_object")?;
    let mut value = serde_json::to_value(current).map_err(|e| e.to_string())?;
    value.as_object_mut().unwrap().extend(patch.clone());
    let settings: Settings =
        serde_json::from_value(value).map_err(|e| format!("webui.error.invalid_settings|{e}"))?;
    validate_settings(&settings)?;
    Ok(settings)
}

fn save_preference(path: &Path, settings: &Settings, selected: &str) -> Result<(), String> {
    let parent = path.parent().ok_or("webui.error.settings_path")?;
    fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    let mut file = tempfile::NamedTempFile::new_in(parent).map_err(|e| e.to_string())?;
    serde_json::to_writer_pretty(
        &mut file,
        &Preference {
            selected: selected.into(),
            settings: settings.clone(),
        },
    )
    .map_err(|e| e.to_string())?;
    file.flush().map_err(|e| e.to_string())?;
    file.as_file().sync_all().map_err(|e| e.to_string())?;
    file.persist(path).map_err(|e| e.to_string())?;
    Ok(())
}

#[derive(Default)]
pub struct Registry {
    base_roots: Vec<Root>,
    roots: Vec<Root>,
    preference: PathBuf,
    settings: Settings,
    selected: String,
    pub active: Option<Entry>,
    pub requests: usize,
    pub switching: bool,
    warning: Option<String>,
}

pub struct WebUiState(pub Mutex<Registry>);

impl Registry {
    pub fn starts_builtin(&self) -> bool {
        self.active.as_ref().is_some_and(|entry| entry.id == "builtin")
    }

    fn load_startup(&mut self, data_root: &Path) -> String {
        let path = data_root.join("webui");
        if !self.base_roots.iter().any(|r| r.source == "data") {
            self.base_roots.push(Root {
                source: "data".into(),
                path: path.clone(),
            });
        }
        self.preference = path.join("selection.json");
        let saved = match fs::read(&self.preference) {
            Ok(bytes) => match serde_json::from_slice::<Preference>(&bytes) {
                Ok(saved) if validate_settings(&saved.settings).is_ok() => saved,
                _ => {
                    self.warning = Some("webui.error.saved_invalid".into());
                    Preference::default()
                }
            },
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => Preference::default(),
            Err(error) => {
                self.warning = Some(format!("webui.error.read_settings|{error}"));
                Preference::default()
            }
        };
        self.settings = saved.settings;
        self.selected = saved.selected;
        self.roots = roots_for(&self.base_roots, &self.settings);
        if dev_server_url().is_some() {
            "builtin".into()
        } else {
            std::env::var("LUNA_WEB_UI")
                .ok()
                .filter(|v| !v.is_empty())
                .unwrap_or_else(|| {
                    if self.settings.remember_last_ui {
                        self.selected.clone()
                    } else {
                        self.settings.startup_ui.clone()
                    }
                })
        }
    }
}

// Prepare state before WebView creation so even the first script sees the
// correct preference path, roots and active entry. No writes before arbitration.
pub fn prepare(context: &mut tauri::Context<tauri::Wry>, startup: &crate::startup::Startup) -> Registry {
    let install = std::env::current_exe().expect("Missing executable path").with_file_name("webui");
    let roots = vec![Root { source: "install".into(), path: install }];
    let mut registry = Registry {
        roots: roots.clone(),
        base_roots: roots,
        selected: "builtin".into(),
        ..Registry::default()
    };
    let Ok(native) = &startup.launcher else { return registry };
    registry.preference = native.data_root.join("webui/selection.json");
    // Keep bootstrap for warnings, theme overrides and dev-server URLs.
    if startup.requires_developer_warning() || tauri::is_dev() || dev_server_url().is_some()
        || std::env::var("LUNA_NEO_THEME").ok().as_deref() == Some("melody")
    {
        return registry;
    }
    let selected = registry.load_startup(&native.data_root);
    // A changed selection still needs the post-arbitration save in select_ui.
    if selected == registry.selected && registry.warning.is_none()
        && !registry.settings.show_manager_on_start
    {
        if let Some(main) = context.config_mut().app.windows.iter_mut().find(|w| w.label == "main") {
            if selected == "builtin" {
                main.url = tauri::WebviewUrl::App("index.html".into());
                registry.active = Some(builtin());
            } else if cfg!(windows) {
                if let Some(entry) = find_entry(&registry.roots, &selected).filter(|e| e.error.is_none()) {
                    main.url = tauri::WebviewUrl::External(external_url());
                    main.decorations = entry.native_frame;
                    registry.active = Some(entry);
                }
            }
        }
    }
    registry
}

fn builtin() -> Entry {
    Entry {
        id: "builtin".into(),
        name: "Built-in Neo UI".into(),
        version: env!("CARGO_PKG_VERSION").into(),
        description: "The Vue / Quasar interface bundled with the launcher".into(),
        source: "builtin".into(),
        path: None,
        error: None,
        native_frame: false,
    }
}

fn scan(roots: &[Root]) -> Vec<Entry> {
    scan_matching(roots, None)
}

fn find_entry(roots: &[Root], id: &str) -> Option<Entry> {
    scan_matching(roots, Some(id)).into_iter().find(|entry| entry.id == id)
}

fn scan_matching(roots: &[Root], target: Option<&str>) -> Vec<Entry> {
    let mut entries = vec![builtin()];
    for root in roots {
        if target.is_some_and(|id| !id.starts_with(&format!("{}/", root.source))) {
            continue;
        }
        let Ok(canonical_root) = root.path.canonicalize() else {
            continue;
        };
        let Ok(children) = fs::read_dir(&root.path) else {
            continue;
        };
        for child in children.flatten() {
            let folder = child.file_name().to_string_lossy().into_owned();
            let id = format!("{}/{}", root.source, folder);
            if target.is_some_and(|wanted| wanted != id) || !child.path().is_dir() {
                continue;
            }
            let mut entry = Entry {
                id,
                name: folder,
                version: String::new(),
                description: String::new(),
                source: root.source.clone(),
                path: Some(child.path()),
                error: None,
                native_frame: true,
            };
            let check = || -> Result<Manifest, String> {
                let path = child.path().canonicalize().map_err(|e| e.to_string())?;
                if !path.starts_with(&canonical_root) {
                    return Err("webui.error.outside_webui".into());
                }
                safe_asset(&path, "/index.html")
                    .map_err(|_| "webui.error.missing_index".to_string())?;
                let manifest_path = path.join("webui.json");
                if !manifest_path.exists() {
                    return Ok(Manifest::default());
                }
                let manifest = safe_asset(&path, "/webui.json")?;
                if fs::metadata(&manifest).map_err(|e| e.to_string())?.len() > 65536 {
                    return Err("webui.error.manifest_too_large".into());
                }
                let manifest: Manifest =
                    serde_json::from_slice(&fs::read(manifest).map_err(|e| e.to_string())?)
                        .map_err(|e| format!("webui.error.manifest_invalid|{e}"))?;
                if manifest.api_version.unwrap_or(1) != 1 {
                    return Err("webui.error.api_version".into());
                }
                Ok(manifest)
            };
            match check() {
                Ok(m) => {
                    if let Some(name) = m.name.filter(|v| !v.trim().is_empty()) {
                        entry.name = name;
                    }
                    entry.version = m.version.unwrap_or_default();
                    entry.description = m.description.unwrap_or_default();
                    entry.native_frame = m.native_frame.unwrap_or(true);
                }
                Err(error) => entry.error = Some(error),
            }
            entries.push(entry);
            if target.is_some() {
                return entries;
            }
        }
    }
    entries[1..].sort_by(|a, b| a.id.cmp(&b.id));
    entries
}

// Canonicalization also rejects symlinks/junctions that leave the selected UI.
fn safe_asset(root: &Path, uri: &str) -> Result<PathBuf, String> {
    let decoded = percent_encoding::percent_decode_str(uri)
        .decode_utf8()
        .map_err(|e| e.to_string())?;
    let relative = decoded.trim_start_matches('/');
    if relative.contains(['\\', ':', '\0']) {
        return Err("Invalid asset path".into());
    }
    let path = Path::new(if relative.is_empty() {
        "index.html"
    } else {
        relative
    });
    if path
        .components()
        .any(|c| !matches!(c, Component::Normal(_)))
    {
        return Err("Invalid asset path".into());
    }
    let root = root.canonicalize().map_err(|e| e.to_string())?;
    let file = root.join(path).canonicalize().map_err(|e| e.to_string())?;
    if !file.starts_with(&root) || !file.is_file() {
        return Err("Asset outside Web UI root".into());
    }
    Ok(file)
}

pub fn serve(
    app: &tauri::AppHandle,
    request: tauri::http::Request<Vec<u8>>,
) -> tauri::http::Response<Vec<u8>> {
    let result = (|| -> Result<(Vec<u8>, String), String> {
        if request.method() != "GET" && request.method() != "HEAD" {
            return Err("Method not allowed".into());
        }
        let root = app
            .state::<WebUiState>()
            .0
            .lock()
            .map_err(|e| e.to_string())?
            .active
            .as_ref()
            .and_then(|e| e.path.clone())
            .ok_or("No external Web UI selected")?;
        let path = safe_asset(&root, request.uri().path())?;
        let bytes = fs::read(&path).map_err(|e| e.to_string())?;
        let mime = tauri::utils::mime_type::MimeType::parse_with_fallback(
            &bytes,
            &path.to_string_lossy(),
            tauri::utils::mime_type::MimeType::OctetStream,
        );
        Ok((bytes, mime))
    })();
    let (code, body, mime) = match result {
        Ok((bytes, mime)) => (200, bytes, mime),
        Err(_) => (
            404,
            b"Web UI file unavailable. Use Ctrl+Shift+U to select the built-in UI.".to_vec(),
            "text/plain; charset=utf-8".into(),
        ),
    };
    tauri::http::Response::builder()
        .status(code)
        .header("Content-Type", mime)
        .header("Cache-Control", "no-store")
        .header("X-Content-Type-Options", "nosniff")
        .body(if request.method() == "HEAD" {
            Vec::new()
        } else {
            body
        })
        .unwrap()
}

#[derive(Serialize)]
pub struct Catalog {
    entries: Vec<Entry>,
    roots: Vec<Root>,
    active: String,
    warning: Option<String>,
    #[serde(rename = "settingsPath")]
    settings_path: PathBuf,
    #[serde(rename = "startupOverride")]
    startup_override: Option<String>,
}

#[tauri::command]
pub fn webui_list(state: State<'_, WebUiState>) -> Result<Catalog, String> {
    let s = state.0.lock().map_err(|e| e.to_string())?;
    Ok(Catalog {
        entries: scan(&s.roots),
        roots: s.roots.clone(),
        active: s
            .active
            .as_ref()
            .map(|e| e.id.clone())
            .unwrap_or_else(|| "builtin".into()),
        warning: s.warning.clone(),
        settings_path: s.preference.clone(),
        startup_override: std::env::var("LUNA_WEB_UI").ok().filter(|v| !v.is_empty()),
    })
}

#[tauri::command]
pub fn webui_settings_get(state: State<'_, WebUiState>) -> Result<Settings, String> {
    Ok(state.0.lock().map_err(|e| e.to_string())?.settings.clone())
}

#[tauri::command]
pub fn webui_settings_update(
    state: State<'_, WebUiState>,
    patch: serde_json::Value,
) -> Result<Settings, String> {
    let mut s = state.0.lock().map_err(|e| e.to_string())?;
    let settings = merge_settings(&s.settings, patch)?;
    let roots = roots_for(&s.base_roots, &settings);
    if !scan(&roots)
        .iter()
        .any(|entry| entry.id == settings.startup_ui && entry.error.is_none())
    {
        return Err("webui.error.startup_unavailable".into());
    }
    // Commit only after a successful atomic write. Changing discovery does not
    // navigate or invalidate the active bundle's resource root.
    save_preference(&s.preference, &settings, &s.selected)?;
    s.settings = settings.clone();
    s.roots = roots;
    s.warning = None;
    Ok(settings)
}

fn parse_dev_server_url(raw: &str) -> Option<tauri::Url> {
    let trimmed = raw.trim();
    if trimmed.is_empty() {
        return None;
    }
    let mut url = tauri::Url::parse(trimmed).ok()?;
    if url.scheme() != "http" {
        return None;
    }
    match url.host_str() {
        Some("localhost") | Some("127.0.0.1") | Some("[::1]") => {}
        _ => return None,
    }
    if !url.path().ends_with('/') {
        let path = format!("{}/", url.path());
        url.set_path(&path);
    }
    Some(url)
}

pub fn dev_server_url() -> Option<tauri::Url> {
    std::env::var("LUNA_NEO_DEV_URL")
        .ok()
        .as_deref()
        .and_then(parse_dev_server_url)
}

fn resolve_app_url(path: &str, dev_base: Option<&tauri::Url>) -> tauri::Url {
    if let Some(base) = dev_base {
        let dev_path = if let Some(rest) = path.strip_prefix("index.html") {
            rest.trim_start_matches('/')
        } else {
            path.trim_start_matches('/')
        };
        return base.join(dev_path).unwrap_or_else(|_| base.clone());
    }
    let base = if cfg!(any(windows, target_os = "android")) {
        "http://tauri.localhost/"
    } else {
        "tauri://localhost/"
    };
    tauri::Url::parse(base).unwrap().join(path).unwrap()
}

pub fn app_url(path: &str) -> tauri::Url {
    resolve_app_url(path, dev_server_url().as_ref())
}

#[tauri::command]
pub fn webui_select(
    app: tauri::AppHandle,
    state: State<'_, WebUiState>,
    id: String,
) -> Result<(), String> {
    select_ui(&app, &state, id, false)
}

fn external_url() -> tauri::Url {
    tauri::Url::parse(if cfg!(any(windows, target_os = "android")) {
        "http://webui.localhost/"
    } else {
        "webui://localhost/"
    }).unwrap()
}

fn select_ui(app: &tauri::AppHandle, state: &WebUiState, id: String, startup: bool) -> Result<(), String> {
    if app.state::<crate::startup::Startup>().requires_developer_warning() {
        return Err("webui.error.busy".into());
    }
    let mut s = state.0.lock().map_err(|e| e.to_string())?;
    if s.requests != 0 || s.switching {
        return Err("webui.error.busy".into());
    }
    let entry = if id == "builtin" {
        builtin()
    } else {
        match find_entry(&s.roots, &id) {
            Some(entry) if entry.error.is_none() => entry,
            _ if startup => {
                s.warning = Some(format!("webui.error.selected_unavailable|{id}"));
                builtin()
            }
            Some(entry) => return Err(entry.error.unwrap_or_else(|| "webui.error.not_found".into())),
            None => return Err("webui.error.not_found".into()),
        }
    };
    let id = entry.id.clone();
    let window = app.get_webview_window("main").ok_or("webui.error.main_window")?;
    let url = if entry.path.is_none() {
        // The test launcher can request a deterministic shell without
        // modifying the user's persisted localStorage. Normal launches keep
        // the user's selected shell and use the plain built-in URL.
        if std::env::var("LUNA_NEO_THEME").ok().as_deref() == Some("melody") {
            app_url("index.html?theme=melody")
        } else {
            app_url("index.html")
        }
    } else {
        external_url()
    };
    // Navigation keeps the Tauri process and launcher sidecar alive. Protect
    // request/reply and login interactions from disappearing with the old page.
    // The built-in window is created frameless already. Calling
    // `set_decorations(false)` again on Windows can change the client size
    // without changing the requested native size; persisting that transient
    // rectangle makes every launch accumulate the same frame offset. Use the
    // registry's previous entry to decide whether a real shell transition is
    // needed instead of probing the platform state during startup.
    let previous_frame = s.active.as_ref().map(|active| active.native_frame);
    let decorations_changed = previous_frame
        .map(|previous| previous != entry.native_frame)
        .unwrap_or(entry.native_frame);
    if decorations_changed {
        window
            .set_decorations(entry.native_frame)
            .map_err(|e| e.to_string())?;
    }
    let previous = s.active.replace(entry);
    s.switching = true;
    if let Err(error) = window.navigate(url) {
        s.active = previous;
        s.switching = false;
        return Err(error.to_string());
    }
    s.selected = id;
    if let Err(error) = save_preference(&s.preference, &s.settings, &s.selected) {
        s.warning = Some(format!("webui.error.save_selection|{error}"));
    }
    Ok(())
}

#[tauri::command]
pub async fn webui_initialize(app: tauri::AppHandle) -> Result<(), String> {
    if app.state::<crate::startup::Startup>().requires_developer_warning() {
        return Ok(());
    }
    // The native context came from this very MCP process. Selecting a UI
    // need not wait for the account and instance databases to be ready.
    let startup = app.state::<crate::startup::Startup>();
    let context = startup.launcher.as_ref().map_err(Clone::clone)?;
    drop(crate::ensure_sidecar(&app, &app.state())?);
    let selected = {
        let state = app.state::<WebUiState>();
        let mut s = state.0.lock().map_err(|e| e.to_string())?;
        s.load_startup(&context.data_root)
    };
    select_ui(&app, &app.state::<WebUiState>(), selected, true)?;
    let show_manager = app
        .state::<WebUiState>()
        .0
        .lock()
        .map_err(|e| e.to_string())?
        .settings
        .show_manager_on_start;
    if show_manager {
        webui_manager(app).await?;
    }
    Ok(())
}

#[tauri::command]
pub async fn webui_manager(app: tauri::AppHandle) -> Result<(), String> {
    if let Some(window) = app.get_webview_window("webui-manager") {
        window.show().map_err(|e| e.to_string())?;
        return window.set_focus().map_err(|e| e.to_string());
    }
    let mut builder = tauri::WebviewWindowBuilder::new(
        &app,
        "webui-manager",
        tauri::WebviewUrl::App("webui-manager.html".into()),
    )
    .title("Web UI manager")
    .inner_size(680.0, 640.0)
    .min_inner_size(440.0, 360.0);
    if let Some(path) = &app.state::<crate::startup::Startup>().webview_data_dir {
        builder = builder.data_directory(path.clone());
    }
    builder.build().map_err(|e| e.to_string())?;
    Ok(())
}

#[tauri::command]
pub fn webui_open_folder(state: State<'_, WebUiState>, source: String) -> Result<(), String> {
    let path = state
        .0
        .lock()
        .map_err(|e| e.to_string())?
        .roots
        .iter()
        .find(|r| r.source == source)
        .map(|r| r.path.clone())
        .ok_or("webui.error.directory_unavailable")?;
    fs::create_dir_all(&path).map_err(|e| e.to_string())?;
    tauri_plugin_opener::reveal_item_in_dir(path).map_err(|e| e.to_string())
}

pub fn setup(app: &mut tauri::App) -> Result<(), Box<dyn std::error::Error>> {
    // GTK's show_all() can reveal a hidden menu bar when the window is shown
    // again. On Linux the injected Web UI bridge handles Ctrl+Shift+U instead.
    #[cfg(not(target_os = "linux"))]
    setup_menu(app)?;
    if let Some(window) = app.get_webview_window("main") {
        if std::env::var("LUNA_NEO_DEVTOOLS").ok().as_deref() == Some("1") {
            window.open_devtools();
        }
    }
    Ok(())
}

#[cfg(not(target_os = "linux"))]
fn setup_menu(app: &tauri::App) -> tauri::Result<()> {
    let manage = tauri::menu::MenuItem::with_id(
        app,
        "webui-manager",
        "Web UI manager",
        true,
        Some("CmdOrCtrl+Shift+U"),
    )?;
    let submenu = tauri::menu::Submenu::with_items(app, "Web UI", true, &[&manage])?;
    let menu = tauri::menu::Menu::with_items(app, &[&submenu])?;
    app.set_menu(menu)?;
    #[cfg(not(target_os = "macos"))]
    if let Some(window) = app.get_webview_window("main") {
        window.hide_menu()?;
    }
    app.on_menu_event(|app, event| {
        if event.id().as_ref() == "webui-manager" {
            // WebView2 window creation must run outside the native event handler.
            let app = app.clone();
            tauri::async_runtime::spawn(async move {
                let _ = webui_manager(app).await;
            });
        }
    });
    Ok(())
}

pub struct RequestLease(tauri::AppHandle);
impl RequestLease {
    pub fn acquire(app: &tauri::AppHandle) -> Result<Self, String> {
        let state = app.state::<WebUiState>();
        let mut s = state.0.lock().map_err(|e| e.to_string())?;
        if s.switching {
            return Err("webui.error.switching".into());
        }
        s.requests += 1;
        Ok(Self(app.clone()))
    }
}
impl Drop for RequestLease {
    fn drop(&mut self) {
        if let Ok(mut s) = self.0.state::<WebUiState>().0.lock() {
            s.requests -= 1;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn settings_roundtrip_and_legacy_selection() {
        let legacy: Preference = serde_json::from_str(r#"{"selected":"data/old"}"#).unwrap();
        assert_eq!(legacy.selected, "data/old");
        assert!(legacy.settings.remember_last_ui);
        let dir = tempfile::tempdir().unwrap();
        let settings = merge_settings(&Settings::default(), serde_json::json!({
            "rememberLastUi": false, "startupUi": "data/example", "additionalDirectories": [dir.path()]
        })).unwrap();
        let preference = dir.path().join("config/selection.json");
        save_preference(&preference, &settings, "builtin").unwrap();
        save_preference(&preference, &settings, "data/other").unwrap();
        let saved: Preference = serde_json::from_slice(&fs::read(&preference).unwrap()).unwrap();
        assert_eq!(saved.selected, "data/other");
        assert_eq!(saved.settings, settings);
        for patch in [
            serde_json::json!({"typo":true}),
            serde_json::json!({"rememberLastUi":"false"}),
            serde_json::json!({"additionalDirectories":["relative/path"]}),
            serde_json::json!({"startupUi":""}),
        ] {
            assert!(merge_settings(&settings, patch).is_err());
        }
    }
    #[test]
    fn configured_roots_keep_stable_ids_when_reordered() {
        let dir = tempfile::tempdir().unwrap();
        let a = dir.path().join("A");
        let b = dir.path().join("B");
        let base = vec![Root {
            source: "install".into(),
            path: a.clone(),
        }];
        let mut settings = Settings {
            scan_install_directory: false,
            additional_directories: vec![a, b],
            ..Settings::default()
        };
        let first = roots_for(&base, &settings);
        settings.additional_directories.reverse();
        let second = roots_for(&base, &settings);
        assert_eq!(first[0].source, second[1].source);
        assert_eq!(first[1].source, second[0].source);
        settings.scan_install_directory = true;
        assert_eq!(roots_for(&base, &settings).len(), 2);
    }
    #[test]
    fn discovers_both_locations_and_reports_broken_bundles() {
        let dir = tempfile::tempdir().unwrap();
        let roots = ["install", "data"].map(|source| Root {
            source: source.into(),
            path: dir.path().join(source),
        });
        for root in &roots {
            fs::create_dir_all(root.path.join("same-name")).unwrap();
            fs::write(root.path.join("same-name/index.html"), "<h1>Hello</h1>").unwrap();
        }
        fs::write(
            roots[1].path.join("same-name/webui.json"),
            r#"{"name":"Test UI","apiVersion":1,"nativeFrame":false}"#,
        )
        .unwrap();
        fs::create_dir(roots[1].path.join("broken")).unwrap();
        fs::create_dir(roots[1].path.join("bad-manifest")).unwrap();
        fs::write(roots[1].path.join("bad-manifest/index.html"), "hello").unwrap();
        fs::write(roots[1].path.join("bad-manifest/webui.json"), "not json").unwrap();
        let entries = scan(&roots);
        assert_eq!(entries.len(), 5);
        assert_eq!(entries[0].id, "builtin");
        assert!(entries
            .iter()
            .any(|e| e.id == "install/same-name" && e.error.is_none()));
        assert!(entries
            .iter()
            .any(|e| e.id == "data/same-name" && e.name == "Test UI" && !e.native_frame));
        assert_eq!(entries.iter().filter(|e| e.error.is_some()).count(), 2);
        assert!(!find_entry(&roots, "data/same-name").unwrap().native_frame);
        assert!(find_entry(&roots, "data/bad-manifest").unwrap().error.is_some());
        assert!(find_entry(&roots, "install/broken").is_none());
        assert!(find_entry(&roots, "data/../install/same-name").is_none());
    }
    #[test]
    fn serves_relative_assets_and_rejects_escape_paths() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("ui");
        fs::create_dir_all(root.join("assets")).unwrap();
        fs::write(root.join("index.html"), "index").unwrap();
        fs::write(root.join("assets/icon.svg"), "svg").unwrap();
        fs::write(dir.path().join("secret"), "outside").unwrap();
        assert_eq!(
            fs::read_to_string(safe_asset(&root, "/").unwrap()).unwrap(),
            "index"
        );
        assert!(safe_asset(&root, "/assets/%E5%9B%BE%E6%A0%87.svg").is_ok());
        for path in [
            "/../secret",
            "/%2e%2e/secret",
            "/assets/../../secret",
            "/C:/secret",
            "/..%5csecret",
            "/%00",
            "/missing.js",
        ] {
            assert!(safe_asset(&root, path).is_err(), "{path}");
        }
    }
    #[test]
    fn dev_server_url_only_accepts_loopback_http() {
        let dev = parse_dev_server_url("http://localhost:9000").unwrap();
        assert_eq!(
            resolve_app_url("index.html", Some(&dev)).as_str(),
            "http://localhost:9000/"
        );
        assert_eq!(
            resolve_app_url("index.html?instanceEditor=abc", Some(&dev)).as_str(),
            "http://localhost:9000/?instanceEditor=abc"
        );
        assert!(parse_dev_server_url("http://127.0.0.1:9000/").is_some());
        assert!(parse_dev_server_url("https://localhost:9000").is_none());
        assert!(parse_dev_server_url("http://example.com:9000").is_none());
        assert!(parse_dev_server_url("").is_none());
    }
}
