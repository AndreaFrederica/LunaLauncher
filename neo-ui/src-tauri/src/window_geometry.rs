// SPDX-License-Identifier: MPL-2.0
//! Persistent native window geometry for the Neo UI shell.
//!
//! Geometry belongs to the launcher data directory, alongside the other Web
//! UI settings. It is intentionally kept outside WebView storage so the
//! native window opens at the same size for every theme and every WebView.

use serde::{Deserialize, Serialize};
use std::{path::PathBuf, sync::Mutex};
use tauri::{Manager, Window};

const DEFAULT_MAIN_WIDTH: f64 = 1200.0;
const DEFAULT_MAIN_HEIGHT: f64 = 800.0;
const MIN_MAIN_WIDTH: f64 = 720.0;
const MIN_MAIN_HEIGHT: f64 = 480.0;
const MAX_MAIN_WIDTH: f64 = 10000.0;
const MAX_MAIN_HEIGHT: f64 = 10000.0;

#[derive(Clone, Copy, Debug, Deserialize, Serialize)]
struct Size {
    width: f64,
    height: f64,
}

#[derive(Debug, Default, Deserialize, Serialize)]
struct Geometry {
    main: Option<Size>,
}

fn path(app: &tauri::AppHandle) -> Result<PathBuf, String> {
    let startup = app.state::<crate::startup::Startup>();
    let context = startup.launcher.as_ref().map_err(Clone::clone)?;
    Ok(context.data_root.join("webui").join("window-geometry.json"))
}

fn clamp_size(size: Size) -> Size {
    Size {
        width: size.width.clamp(MIN_MAIN_WIDTH, MAX_MAIN_WIDTH),
        height: size.height.clamp(MIN_MAIN_HEIGHT, MAX_MAIN_HEIGHT),
    }
}

// Apply logical dimensions before Tauri creates the native window. The
// WebView and the first visible frame then share the same client area.
pub fn prepare(
    context: &mut tauri::Context<tauri::Wry>,
    startup: &crate::startup::Startup,
    builtin: bool,
) -> crate::melody::HostState {
    let state = crate::melody::HostState::default();
    let Ok(native) = &startup.launcher else { return state };
    let Some(main) = context.config_mut().app.windows.iter_mut().find(|w| w.label == "main") else { return state };
    let root = native.data_root.join("webui");
    let saved = std::fs::read(root.join("window-geometry.json")).ok()
        .and_then(|bytes| serde_json::from_slice::<Geometry>(&bytes).ok())
        .and_then(|geometry| geometry.main).map(clamp_size)
        .unwrap_or(Size { width: DEFAULT_MAIN_WIDTH, height: DEFAULT_MAIN_HEIGHT });
    main.width = saved.width;
    main.height = saved.height;
    let forced = std::env::var("LUNA_NEO_THEME").ok().as_deref() == Some("melody")
        && std::env::var("LUNA_WEB_UI").map_or(true, |ui| ui.is_empty() || ui == "builtin");
    let melody = builtin && std::fs::read(root.join("neo-ui-preferences.json")).ok()
        .and_then(|bytes| serde_json::from_slice::<serde_json::Value>(&bytes).ok())
        .is_some_and(|prefs| prefs["shell"] == "melody");
    if melody || forced {
        if let Some((width, height)) = crate::melody::launcher_size() {
            main.width = width;
            main.height = height;
            let previous = tauri::LogicalSize::new(saved.width, saved.height);
            return crate::melody::HostState(Mutex::new(Some((previous.into(), main.resizable))));
        }
    }
    state
}

pub fn save_main(window: &Window) -> Result<(), String> {
    // Do not overwrite the regular shell geometry with Melody or a transient size.
    if window.state::<crate::melody::HostState>().0.lock().map_err(|e| e.to_string())?.is_some()
        || window.is_minimized().unwrap_or(false) || window.is_maximized().unwrap_or(false) {
        return Ok(());
    }
    let physical = window.inner_size().map_err(|error| error.to_string())?;
    let scale = window.scale_factor().unwrap_or(1.0).max(0.01);
    let size = Size {
        width: f64::from(physical.width) / scale,
        height: f64::from(physical.height) / scale,
    };
    let size = clamp_size(size);
    let file_path = path(window.app_handle())?;
    let parent = file_path
        .parent()
        .ok_or_else(|| "窗口尺寸路径无效".to_string())?;
    std::fs::create_dir_all(parent).map_err(|error| error.to_string())?;
    let geometry = Geometry { main: Some(size) };
    let mut file = tempfile::NamedTempFile::new_in(parent).map_err(|error| error.to_string())?;
    serde_json::to_writer(&mut file, &geometry).map_err(|error| error.to_string())?;
    use std::io::Write;
    file.flush().map_err(|error| error.to_string())?;
    file.persist(file_path).map_err(|error| error.to_string())?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sizes_are_clamped_to_native_window_limits() {
        let size = clamp_size(Size { width: 1.0, height: 20_000.0 });
        assert_eq!(size.width, MIN_MAIN_WIDTH);
        assert_eq!(size.height, MAX_MAIN_HEIGHT);
        assert_eq!(DEFAULT_MAIN_WIDTH, 1200.0);
        assert_eq!(DEFAULT_MAIN_HEIGHT, 800.0);
    }
}
