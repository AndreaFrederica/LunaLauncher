// SPDX-License-Identifier: MPL-2.0
use std::collections::{HashMap, HashSet};
use std::sync::Mutex;
use tauri::{AppHandle, Emitter, Manager, WebviewWindow, WindowEvent};

const MAX_IDLE_POOL: usize = 1;
const DARK_BG: tauri::window::Color = tauri::window::Color(28, 30, 34, 255);

#[derive(Clone, serde::Serialize)]
#[serde(rename_all = "camelCase")]
pub struct StandaloneAssignment {
    pub mode: String,
    pub instance_id: String,
    pub instance_name: String,
    pub kind: String,
}

#[derive(Default)]
struct PoolInner {
    next_id: u64,
    prewarm_scheduled: bool,
    shutting_down: bool,
    idle: Vec<String>,
    active: HashMap<String, String>,
    label_to_key: HashMap<String, String>,
    ready_labels: HashSet<String>,
    pending_assign: HashMap<String, StandaloneAssignment>,
}

pub struct StandalonePoolState(Mutex<PoolInner>);

impl Default for StandalonePoolState {
    fn default() -> Self {
        Self(Mutex::new(PoolInner::default()))
    }
}

pub fn is_pool_label(label: &str) -> bool {
    label.starts_with("standalone-pool-")
}

fn next_label(inner: &mut PoolInner) -> String {
    inner.next_id += 1;
    format!("standalone-pool-{}", inner.next_id)
}

fn build_window(
    app: &AppHandle,
    label: String,
    path: &str,
    title: &str,
    width: f64,
    height: f64,
) -> Result<WebviewWindow, String> {
    let mut builder = tauri::WebviewWindowBuilder::new(
        app,
        label,
        tauri::WebviewUrl::External(crate::webui::app_url(path)),
    )
    .title(title)
    .decorations(false)
    .visible(false)
    .background_color(DARK_BG)
    .inner_size(width, height)
    .min_inner_size(720.0, 480.0);
    if let Some(dir) = &app.state::<crate::startup::Startup>().webview_data_dir {
        builder = builder.data_directory(dir.clone());
    }
    builder.build().map_err(|e| e.to_string())
}

/// Schedule initial background prewarming once the main window finishes loading.
pub fn schedule_initial_prewarm(app: AppHandle, builtin: bool) {
    let should_schedule = {
        let state = app.state::<StandalonePoolState>();
        let mut inner = match state.0.lock() {
            Ok(guard) => guard,
            Err(_) => return,
        };
        if inner.prewarm_scheduled || inner.shutting_down {
            false
        } else {
            inner.prewarm_scheduled = true;
            true
        }
    };
    if !should_schedule {
        return;
    }
    std::thread::spawn(move || {
        // The hidden editor also starts a renderer. Give the main WebView2
        // first use of the host while its instance list is still loading.
        // Other shells and empty profiles might never request icons.
        std::thread::sleep(std::time::Duration::from_millis(1200));
        if cfg!(windows) && builtin {
            for _ in 0..24 {
                if crate::webview_startup::home_icons_loaded() { break; }
                if app.get_webview_window("main").is_none() { return; }
                std::thread::sleep(std::time::Duration::from_millis(200));
            }
        }
        replenish_idle(&app);
    });
}

fn spawn_replenish(app: AppHandle) {
    std::thread::spawn(move || {
        std::thread::sleep(std::time::Duration::from_millis(250));
        replenish_idle(&app);
    });
}

fn replenish_idle(app: &AppHandle) {
    let label = {
        let state = app.state::<StandalonePoolState>();
        let mut inner = match state.0.lock() {
            Ok(guard) => guard,
            Err(_) => return,
        };
        if inner.shutting_down {
            return;
        }
        inner.idle.retain(|l| app.get_webview_window(l).is_some());
        if inner.idle.len() >= MAX_IDLE_POOL {
            return;
        }
        let label = next_label(&mut inner);
        inner.idle.push(label.clone());
        label
    };
    if build_window(
        app,
        label.clone(),
        "index.html?standalonePool=1",
        "Luna Launcher",
        980.0,
        760.0,
    )
    .is_err()
    {
        let state = app.state::<StandalonePoolState>();
        if let Ok(mut inner) = state.0.lock() {
            inner.idle.retain(|l| l != &label);
        };
    }
}

pub fn open_standalone(
    app: &AppHandle,
    slot_key: String,
    assignment: StandaloneAssignment,
    cold_path: String,
    title: String,
    width: f64,
    height: f64,
) -> Result<(), String> {
    // 1. Focus existing window if this slot is already open.
    let existing_label = {
        let state = app.state::<StandalonePoolState>();
        let mut inner = state.0.lock().map_err(|_| "pool lock poisoned".to_string())?;
        if let Some(label) = inner.active.get(&slot_key).cloned() {
            if app.get_webview_window(&label).is_some() {
                Some(label)
            } else {
                inner.active.remove(&slot_key);
                inner.label_to_key.remove(&label);
                inner.ready_labels.remove(&label);
                inner.pending_assign.remove(&label);
                None
            }
        } else {
            None
        }
    };
    if let Some(label) = existing_label {
        if let Some(window) = app.get_webview_window(&label) {
            let _ = window.unminimize();
            window.show().map_err(|e| e.to_string())?;
            return window.set_focus().map_err(|e| e.to_string());
        }
    }

    // 2. Try to claim a prewarmed idle window from the pool.
    let claimed = {
        let state = app.state::<StandalonePoolState>();
        let mut inner = state.0.lock().map_err(|_| "pool lock poisoned".to_string())?;
        let mut found = None;
        while let Some(label) = inner.idle.pop() {
            if app.get_webview_window(&label).is_some() {
                let is_ready = inner.ready_labels.contains(&label);
                inner.active.insert(slot_key.clone(), label.clone());
                inner.label_to_key.insert(label.clone(), slot_key.clone());
                if !is_ready {
                    inner.pending_assign.insert(label.clone(), assignment.clone());
                }
                found = Some((label, is_ready));
                break;
            }
            inner.ready_labels.remove(&label);
            inner.pending_assign.remove(&label);
        }
        found
    };

    if let Some((label, is_ready)) = claimed {
        if let Some(window) = app.get_webview_window(&label) {
            let _ = window.set_title(&title);
            let _ = window.set_size(tauri::LogicalSize::new(width, height));
            if is_ready {
                let _ = app.emit_to(&label, "standalone-pool:assign", &assignment);
                let _ = window.unminimize();
                window.show().map_err(|e| e.to_string())?;
                let _ = window.set_focus();
            }
            spawn_replenish(app.clone());
            return Ok(());
        }
    }

    // 3. Cold fallback: build a new hidden window with query params; frontend shows it on first frame.
    let label = {
        let state = app.state::<StandalonePoolState>();
        let mut inner = state.0.lock().map_err(|_| "pool lock poisoned".to_string())?;
        let label = next_label(&mut inner);
        inner.active.insert(slot_key.clone(), label.clone());
        inner.label_to_key.insert(label.clone(), slot_key.clone());
        label
    };
    if let Err(err) = build_window(app, label.clone(), &cold_path, &title, width, height) {
        let state = app.state::<StandalonePoolState>();
        if let Ok(mut inner) = state.0.lock() {
            inner.active.remove(&slot_key);
            inner.label_to_key.remove(&label);
        }
        return Err(err);
    }
    spawn_replenish(app.clone());
    Ok(())
}

/// Called by the frontend standalone host once its event listeners are ready.
/// Returns any pending assignment queued while the window was still warming up.
#[tauri::command]
pub fn standalone_pool_ready(window: WebviewWindow) -> Option<StandaloneAssignment> {
    let label = window.label().to_string();
    let app = window.app_handle();
    let state = app.state::<StandalonePoolState>();
    let mut inner = match state.0.lock() {
        Ok(guard) => guard,
        Err(_) => return None,
    };
    inner.ready_labels.insert(label.clone());
    inner.pending_assign.remove(&label)
}

/// Intercept close requests on pooled windows: hide & recycle when pool has room.
pub fn handle_window_event(window: &tauri::Window, event: &WindowEvent) {
    let label = window.label().to_string();
    if !is_pool_label(&label) {
        return;
    }
    let app = window.app_handle();
    match event {
        WindowEvent::CloseRequested { api, .. } => {
            let recycle = {
                let state = app.state::<StandalonePoolState>();
                let mut inner = match state.0.lock() {
                    Ok(guard) => guard,
                    Err(_) => return,
                };
                if let Some(key) = inner.label_to_key.remove(&label) {
                    inner.active.remove(&key);
                }
                inner.pending_assign.remove(&label);
                inner.idle.retain(|l| l != &label && app.get_webview_window(l).is_some());
                if !inner.shutting_down && inner.idle.len() < MAX_IDLE_POOL {
                    inner.idle.push(label.clone());
                    true
                } else {
                    false
                }
            };
            if recycle {
                api.prevent_close();
                let _ = window.hide();
                let _ = app.emit_to(&label, "standalone-pool:reset", ());
            }
        }
        WindowEvent::Destroyed => {
            let state = app.state::<StandalonePoolState>();
            if let Ok(mut inner) = state.0.lock() {
                if let Some(key) = inner.label_to_key.remove(&label) {
                    inner.active.remove(&key);
                }
                inner.idle.retain(|l| l != &label);
                inner.ready_labels.remove(&label);
                inner.pending_assign.remove(&label);
            };
        }
        _ => {}
    }
}

/// Destroy all pooled standalone windows when the main launcher window closes.
pub fn shutdown(app: &AppHandle) {
    let labels: Vec<String> = {
        let state = app.state::<StandalonePoolState>();
        let mut inner = match state.0.lock() {
            Ok(guard) => guard,
            Err(_) => return,
        };
        inner.shutting_down = true;
        let mut all: Vec<String> = inner.idle.drain(..).collect();
        all.extend(inner.label_to_key.keys().cloned());
        inner.active.clear();
        inner.label_to_key.clear();
        inner.ready_labels.clear();
        inner.pending_assign.clear();
        all
    };
    for label in labels {
        if let Some(window) = app.get_webview_window(&label) {
            let _ = window.destroy();
        }
    }
}
