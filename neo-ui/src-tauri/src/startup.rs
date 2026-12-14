// SPDX-License-Identifier: MPL-2.0
use serde::Deserialize;
use std::{
    path::PathBuf,
    process::Command,
    sync::atomic::{AtomicBool, Ordering},
};
use tauri::{Emitter, Manager};
use tauri_plugin_dialog::{DialogExt, MessageDialogButtons, MessageDialogKind};

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct LauncherContext {
    pub data_root: PathBuf,
    pub instance_id: String,
    #[serde(default)]
    pub developer_build: bool,
    #[serde(default)]
    pub system_locale: String,
}

pub struct Startup {
    pub launcher: Result<LauncherContext, String>,
    pub webview_data_dir: Option<PathBuf>,
    developer_warning_pending: AtomicBool,
}

impl Startup {
    pub fn requires_developer_warning(&self) -> bool {
        self.developer_warning_pending.load(Ordering::Relaxed)
    }
}

pub fn command() -> Result<Command, String> {
    let executable = match std::env::var_os("LUNA_LAUNCHER_CLI").filter(|p| !p.is_empty()) {
        Some(path) => PathBuf::from(path),
        None => std::env::current_exe()
            .map_err(|e| e.to_string())?
            .with_file_name(if cfg!(windows) {
                "lunalauncher-cli.exe"
            } else {
                "lunalauncher"
            }),
    };
    let mut command = Command::new(executable);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        command.creation_flags(0x08000000); // CREATE_NO_WINDOW
    }
    Ok(command)
}

fn launcher_context() -> Result<LauncherContext, String> {
    let mut command = command()?;
    if let Some(path) = std::env::var_os("LUNA_LAUNCHER_DATA").filter(|p| !p.is_empty()) {
        command.arg("--dir").arg(path);
    }
    let output = command
        .args(["--cli", "--print-startup-context"])
        .output()
        .map_err(|e| format!("webui.error.launch_backend|{e}"))?;
    if !output.status.success() {
        // Keep the Web UI usable with an older installed CLI. The context
        // query was added after some packaged launchers were built; those
        // binaries reject the new option before doing any useful work.
        let stderr = String::from_utf8_lossy(&output.stderr);
        if stderr.contains("Unknown option") || stderr.contains("unknown option") {
            let data_root = std::env::var_os("LUNA_LAUNCHER_DATA")
                .map(PathBuf::from)
                .or_else(|| dirs::data_dir().map(|path| path.join("LunaLauncher")))
                .ok_or_else(|| "webui.error.data_directory".to_string())?;
            return Ok(LauncherContext {
                data_root,
                instance_id: "luna-launcher".into(),
                developer_build: false,
                system_locale: String::new(),
            });
        }
        return Err(format!(
            "webui.error.startup_context|{}|{}",
            output.status,
            stderr.trim()
        ));
    }
    let context: LauncherContext =
        serde_json::from_slice(&output.stdout).map_err(|e| format!("webui.error.invalid_context|{e}"))?;
    if !context.data_root.is_absolute()
        || context.instance_id.is_empty()
        || !context
            .instance_id
            .bytes()
            .all(|c| c.is_ascii_alphanumeric())
    {
        return Err("webui.error.invalid_context_data".into());
    }
    Ok(context)
}

pub fn prepare(context: &mut tauri::Context<tauri::Wry>) -> Startup {
    // Scope the official single-instance plugin to the native data directory and
    // version. Resolve that ID before Tauri creates a window or starts MCP.
    let launcher = launcher_context();
    let config = context.config_mut();
    // Match IPC origin validation to the loopback URL selected by the dev launcher.
    if tauri::is_dev() {
        if let Some(url) = crate::webui::dev_server_url() {
            config.build.dev_url = Some(url);
        }
    }
    // On Windows use Tauri's installation-scoped default for every window.
    // The configured main window already uses it: Tauri 2.12 does not pass
    // WindowConfig.data_directory through to the runtime.
    let webview_data_dir = if cfg!(windows) {
        None
    } else {
        dirs::data_local_dir().map(|root| root.join(&config.identifier))
    };
    if let Ok(native) = &launcher {
        config.identifier = format!("{}.{}", config.identifier, native.instance_id);
    }
    let developer_warning_pending = launcher.as_ref().is_ok_and(|native| native.developer_build);
    for window in &mut config.app.windows {
        if window.data_directory.is_none() {
            window.data_directory = webview_data_dir.clone();
        }
        if developer_warning_pending && window.label == "main" {
            window.visible = false;
        }
    }
    Startup {
        launcher,
        webview_data_dir,
        developer_warning_pending: AtomicBool::new(developer_warning_pending),
    }
}

pub fn show_developer_warning(app: &tauri::AppHandle) {
    let startup = app.state::<Startup>();
    if !startup.requires_developer_warning() {
        return;
    }

    let chinese = startup.launcher.as_ref().is_ok_and(|native| native.system_locale.starts_with("zh"));
    let (title, message, accept, decline) = if chinese {
        (
            "LunaLauncher 开发版",
            "此版本仅供测试。请确认你已购买 Minecraft，再继续。",
            "继续",
            "退出",
        )
    } else {
        (
            "LunaLauncher Developer Build",
            "This build is for testing. Continue only if you own Minecraft.",
            "Continue",
            "Exit",
        )
    };
    let handle = app.clone();
    app.dialog()
        .message(message)
        .title(title)
        .kind(MessageDialogKind::Warning)
        .buttons(MessageDialogButtons::OkCancelCustom(accept.into(), decline.into()))
        .show(move |accepted| {
            if !accepted {
                handle.exit(0);
                return;
            }
            let app = handle.clone();
            let _ = handle.run_on_main_thread(move || {
                app.state::<Startup>().developer_warning_pending.store(false, Ordering::Relaxed);
                if let Some(window) = app.get_webview_window("main") {
                    let _ = window.navigate(crate::webui::app_url("webui-bootstrap.html"));
                    let _ = window.show();
                    let _ = window.set_focus();
                }
            });
        });
}

pub fn activate(app: &tauri::AppHandle) {
    let handle = app.clone();
    // Plugins can receive activation on different threads across platforms.
    // Perform window operations on Tauri's main thread.
    let _ = app.run_on_main_thread(move || {
        if handle.state::<Startup>().requires_developer_warning() {
            return;
        }
        if let Some(window) = handle.get_webview_window("main") {
            let _ = window.show();
            let _ = window.unminimize();
            let _ = window.set_focus();
            let _ = window.emit("neo-ui-activated", ());
        }
    });
}
