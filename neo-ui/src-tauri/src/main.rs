// SPDX-License-Identifier: MPL-2.0
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

use serde::Serialize;
use serde_json::{json, Value};
use std::{
    collections::{HashMap, VecDeque},
    io::{BufRead, BufReader, Write},
    process::{Child, ChildStdin, ChildStdout, Command, Stdio},
    sync::{mpsc, Arc, Mutex},
    thread,
};
use tauri::{Emitter, Manager, State};
mod startup;
mod webview_startup;
mod appearance_media;
mod webui;
mod melody;
mod standalone_pool;
mod window_geometry;

#[derive(Default)]
struct Connection {
    pending: HashMap<u64, tauri::async_runtime::Sender<Result<Value, String>>>,
    closed: Option<String>,
}

struct Sidecar {
    child: Child,
    input: Mutex<ChildStdin>,
    connection: Arc<Mutex<Connection>>,
    next_id: Mutex<u64>,
}

struct AppState(Mutex<Option<Sidecar>>);

#[derive(Serialize)]
struct ApiError {
    message: String,
}

// Both the initial handshake and reconnects drain stderr from process start.
struct BackendPipes {
    child: Child,
    input: ChildStdin,
    output: BufReader<ChildStdout>,
    diagnostics: Arc<Mutex<VecDeque<String>>>,
    stderr_closed: mpsc::Receiver<()>,
}

fn spawn_backend(mut command: Command) -> Result<BackendPipes, String> {
    command
        .arg("--mcp")
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    let mut child = command
        .spawn()
        .map_err(|e| format!("Could not start launcher sidecar: {e}"))?;
    let input = child
        .stdin
        .take()
        .ok_or_else(|| "Launcher sidecar stdin is unavailable".to_string())?;
    let output = child
        .stdout
        .take()
        .ok_or_else(|| "Launcher sidecar stdout is unavailable".to_string())?;
    let errors = child
        .stderr
        .take()
        .ok_or("Launcher sidecar stderr is unavailable")?;
    let diagnostics = Arc::new(Mutex::new(VecDeque::new()));
    let error_tail = Arc::clone(&diagnostics);
    let (stderr_done, stderr_closed) = mpsc::channel();
    thread::spawn(move || {
        for line in BufReader::new(errors).lines().map_while(Result::ok) {
            if let Ok(mut tail) = error_tail.lock() {
                tail.push_back(line.chars().take(1024).collect::<String>());
                if tail.len() > 8 {
                    tail.pop_front();
                }
            }
        }
        let _ = stderr_done.send(());
    });
    Ok(BackendPipes {
        child, input, output: BufReader::new(output), diagnostics, stderr_closed,
    })
}

fn start_sidecar(app: &tauri::AppHandle) -> Result<Sidecar, String> {
    let startup = app.state::<startup::Startup>();
    if startup.requires_developer_warning() {
        return Err("webui.error.switching".into());
    }
    let context = startup.launcher.as_ref().map_err(Clone::clone)?;
    let BackendPipes { child, input, output, diagnostics, stderr_closed } =
        if let Some(mut pending) = startup.take_pending()? {
            pending.input.write_all(b"+").map_err(|e| e.to_string())?;
            pending
        } else {
            // Reconnect after an unexpected backend exit using the same data root.
            let mut command = startup::command()?;
            command.arg("--dir").arg(&context.data_root);
            spawn_backend(command)?
        };
    let connection = Arc::new(Mutex::new(Connection::default()));
    let reader_connection = Arc::clone(&connection);
    let reader_app = app.clone();
    let pid = child.id();
    thread::spawn(move || {
        for line in output.lines().map_while(Result::ok) {
            let Ok(mut message) = serde_json::from_str::<Value>(&line) else {
                continue;
            };
            if let Some(id) = message.get("id").and_then(Value::as_u64) {
                if let Some(sender) = reader_connection
                    .lock()
                    .ok()
                    .and_then(|mut c| c.pending.remove(&id))
                {
                    let _ = sender.try_send(Ok(message));
                }
            } else if message.get("method").and_then(Value::as_str) == Some("launcher/event") {
                let _ = reader_app.emit(
                    "launcher-event",
                    message.get_mut("params").map(Value::take).unwrap_or(Value::Null),
                );
            } else if message.get("method").and_then(Value::as_str) == Some("launcher/stream") {
                let _ = reader_app.emit(
                    "launcher-stream",
                    message.get_mut("params").map(Value::take).unwrap_or(Value::Null),
                );
            }
        }
        // Usually both pipes close together. Never leave requests waiting for
        // stderr EOF if a descendant inherited that handle from the backend.
        let _ = stderr_closed.recv_timeout(std::time::Duration::from_millis(200));
        let details = diagnostics
            .lock()
            .map(|tail| tail.iter().cloned().collect::<Vec<_>>().join("\n"))
            .unwrap_or_default();
        let error = if details.contains("data directory is already in use") {
            "webui.error.data_in_use".to_string()
        } else if details.is_empty() {
            "webui.error.backend_exited".to_string()
        } else {
            format!("webui.error.backend_exited|{details}")
        };
        if let Ok(mut connection) = reader_connection.lock() {
            connection.closed = Some(error.clone());
            for (_, sender) in connection.pending.drain() {
                let _ = sender.try_send(Err(error.clone()));
            }
        }
        if let Ok(state) = reader_app.state::<AppState>().0.lock() {
            if state
                .as_ref()
                .is_some_and(|sidecar| sidecar.child.id() == pid)
            {
                let _ = reader_app.emit("launcher-exit", json!({ "message": error }));
            }
        }
    });
    Ok(Sidecar {
        child,
        input: Mutex::new(input),
        connection,
        next_id: Mutex::new(1),
    })
}

fn ensure_sidecar<'a>(
    app: &tauri::AppHandle,
    state: &'a State<'_, AppState>,
) -> Result<std::sync::MutexGuard<'a, Option<Sidecar>>, String> {
    let mut guard = state
        .0
        .lock()
        .map_err(|_| "Launcher state lock is poisoned".to_string())?;
    if let Some(sidecar) = guard.as_mut() {
        if sidecar
            .child
            .try_wait()
            .map_err(|e| e.to_string())?
            .is_some()
        {
            *guard = None;
        }
    }
    if guard.is_none() {
        *guard = Some(start_sidecar(app)?);
    }
    Ok(guard)
}

#[tauri::command]
async fn launcher_request(
    app: tauri::AppHandle,
    state: State<'_, AppState>,
    method: String,
    parameters: Value,
) -> Result<Value, ApiError> {
    let _lease = webui::RequestLease::acquire(&app).map_err(|message| ApiError { message })?;
    let icon_batch = method == "launcher/execute"
        && parameters.get("operation").and_then(Value::as_str) == Some("instance.icons");
    let update_handoff = method == "launcher/execute"
        && parameters.get("operation").and_then(Value::as_str) == Some("launcher.update.apply");
    if !["launcher/execute", "launcher/respond", "launcher/catalog"].contains(&method.as_str()) {
        return Err(ApiError {
            message: "Unsupported protocol method".into(),
        });
    }
    let mut receiver = {
        let guard = ensure_sidecar(&app, &state).map_err(|message| ApiError { message })?;
        let sidecar = guard.as_ref().ok_or_else(|| ApiError {
            message: "Launcher sidecar is unavailable".into(),
        })?;
        let mut id = sidecar.next_id.lock().map_err(|_| ApiError {
            message: "Launcher request counter is unavailable".into(),
        })?;
        let request_id = *id;
        *id += 1;
        // One response per id. Await it without dedicating a blocking worker to each request.
        let (sender, receiver) = tauri::async_runtime::channel(1);
        let mut connection = sidecar.connection.lock().map_err(|_| ApiError {
            message: "Launcher response map is unavailable".into(),
        })?;
        if let Some(message) = &connection.closed {
            return Err(ApiError {
                message: message.clone(),
            });
        }
        connection.pending.insert(request_id, sender);
        drop(connection);
        let request =
            json!({ "jsonrpc": "2.0", "id": request_id, "method": method, "params": parameters });
        let mut input = sidecar.input.lock().map_err(|_| ApiError {
            message: "Launcher stdin is unavailable".into(),
        })?;
        if let Err(error) = writeln!(input, "{}", request).and_then(|_| input.flush()) {
            if let Ok(mut connection) = sidecar.connection.lock() {
                connection.pending.remove(&request_id);
            }
            return Err(ApiError {
                message: format!("Could not write launcher request: {error}"),
            });
        }
        drop(input);
        receiver
    }; // Release state and stdin locks before waiting for a response.
    let mut message = receiver.recv().await.ok_or_else(|| ApiError {
        message: "Launcher sidecar exited before returning a response".into(),
    })?
        .map_err(|message| ApiError { message })?;
    if let Some(error) = message.get("error") {
        return Err(ApiError {
            message: error
                .get("message")
                .and_then(Value::as_str)
                .unwrap_or("Launcher protocol error")
                .to_string(),
        });
    }
    let result = message.get_mut("result").map(Value::take).ok_or_else(|| ApiError {
        message: "Launcher response has no result".into(),
    })?;
    if icon_batch { webview_startup::note_icons(); }
    if update_handoff && result.get("ok").and_then(Value::as_bool) == Some(true)
        && result.pointer("/data/shutdownRequired").and_then(Value::as_bool) == Some(true)
    {
        // Central native handoff applies to every theme. Returning first lets
        // the frontend receive the result; RunEvent::Exit reaps the CLI sidecar.
        let handle = app.clone();
        std::thread::spawn(move || {
            std::thread::sleep(std::time::Duration::from_millis(500));
            handle.exit(0);
        });
    }
    Ok(result)
}

fn percent_encode(value: &str) -> String {
    let mut out = String::new();
    for byte in value.as_bytes() {
        let ch = *byte as char;
        if ch.is_ascii_alphanumeric() || matches!(ch, '-' | '_' | '.' | '~') {
            out.push(ch);
        } else {
            out.push_str(&format!("%{byte:02X}"));
        }
    }
    out
}

#[tauri::command]
async fn open_resource_download(app: tauri::AppHandle, instance: String, kind: String, name: String) -> Result<(), String> {
    let slot_key = format!("resource:{instance}:{kind}");
    let cold_path = format!(
        "index.html?resourceDownload={}&kind={}&name={}",
        percent_encode(&instance),
        percent_encode(&kind),
        percent_encode(&name),
    );
    let assignment = standalone_pool::StandaloneAssignment {
        mode: "resourceDownload".to_string(),
        instance_id: instance,
        instance_name: name.clone(),
        kind,
    };
    standalone_pool::open_standalone(
        &app,
        slot_key,
        assignment,
        cold_path,
        format!("Resource download - {name}"),
        1020.0,
        780.0,
    )
}

#[tauri::command]
async fn open_runtime_debug(app: tauri::AppHandle) -> Result<(), String> {
    let label = "runtime-debug";
    if let Some(window) = app.get_webview_window(label) {
        window.show().map_err(|e| e.to_string())?;
        return window.set_focus().map_err(|e| e.to_string());
    }
    let mut builder = tauri::WebviewWindowBuilder::new(
        &app,
        label,
        tauri::WebviewUrl::External(webui::app_url("index.html?runtimeDebug=1")),
    )
    .title("NeoUI Runtime Debugger")
    .decorations(true)
    .inner_size(1180.0, 760.0)
    .min_inner_size(760.0, 420.0);
    if let Some(path) = &app.state::<startup::Startup>().webview_data_dir {
        builder = builder.data_directory(path.clone());
    }
    builder.build().map_err(|e| e.to_string())?;
    Ok(())
}

#[tauri::command]
fn open_devtools(window: tauri::WebviewWindow) -> Result<(), String> {
    window.open_devtools();
    Ok(())
}

#[tauri::command]
async fn open_instance_editor(app: tauri::AppHandle, id: String, name: String) -> Result<(), String> {
    let slot_key = format!("editor:{id}");
    let cold_path = format!("index.html?instanceEditor={}", percent_encode(&id));
    let assignment = standalone_pool::StandaloneAssignment {
        mode: "instanceEditor".to_string(),
        instance_id: id,
        instance_name: name.clone(),
        kind: String::new(),
    };
    standalone_pool::open_standalone(
        &app,
        slot_key,
        assignment,
        cold_path,
        format!("Instance settings - {name}"),
        980.0,
        760.0,
    )
}

#[derive(Default)]
struct PendingPacks(Mutex<VecDeque<String>>);

impl PendingPacks {
    fn enqueue(&self, args: impl Iterator<Item = String>, cwd: &std::path::Path) {
        let mut args = args.skip(1);
        let source = match args.next().as_deref() {
            Some("--import" | "-I") => args.next(),
            Some(value) if !value.starts_with('-') => Some(value.to_owned()),
            _ => None,
        };
        let Some(source) = source else { return };
        let remote = source.starts_with("https://") || source.starts_with("http://");
        let path = if remote {
            source
        } else {
            let file = cwd.join(&source);
            if !file.is_file() || !["zip", "mrpack", "rar", "tar.gz"].iter()
                .any(|ext| source.to_lowercase().ends_with(&format!(".{ext}"))) {
                return;
            }
            file.to_string_lossy().into_owned()
        };
        if let Ok(mut queue) = self.0.lock() {
            queue.push_back(path);
        }
    }
}

#[tauri::command]
fn take_pack_sources(window: tauri::WebviewWindow, pending: State<'_, PendingPacks>) -> Vec<String> {
    if window.label() != "main" { return vec![]; }
    pending.0.lock().map(|mut q| q.drain(..).collect()).unwrap_or_default()
}

fn main() {
    webview_startup::mark("main");
    // Only request the launcher identity here. The backend still waits for
    // single-instance arbitration before it can start processing requests.
    let identity = thread::spawn(startup::launcher_context);
    let mut context = tauri::generate_context!();
    let builder = tauri::Builder::default();
    let startup = startup::prepare(&mut context, identity.join().expect("startup context thread"));
    webview_startup::mark("identity");
    let registry = webui::prepare(&mut context, &startup);
    let host = window_geometry::prepare(&mut context, &startup, registry.starts_builtin());
    let builtin = registry.starts_builtin();
    let default_home = builtin && host.0.lock().is_ok_and(|state| state.is_none());
    let (context, warm) = webview_startup::prepare(context, default_home);
    let startup_assets = warm.clone();
    webview_startup::mark("configuration");
    builder
        .manage(PendingPacks::default())
        .plugin(tauri_plugin_single_instance::init(|app, args, cwd| {
            app.state::<PendingPacks>().enqueue(args.into_iter(), std::path::Path::new(&cwd));
            let _ = app.emit_to("main", "pack-open", ());
            startup::activate(app)
        }))
        .manage(startup)
        .manage(AppState(Mutex::new(None)))
        .manage(host)
        .manage(standalone_pool::StandalonePoolState::default())
        .manage(webui::WebUiState(Mutex::new(registry)))
        .plugin(tauri_plugin_opener::init())
        .plugin(tauri_plugin_dialog::init())
        .plugin(
            tauri::plugin::Builder::<_, ()>::new("webui")
                // Plugin initialization follows single-instance arbitration and
                // precedes creation of the configured WebView2 windows.
                .setup(move |app, _| {
                    webview_startup::mark("single_instance");
                    if let Some(assets) = &startup_assets { assets.start(); }
                    if !app.state::<startup::Startup>().requires_developer_warning() {
                        // Release the lock immediately. Bootstrap retries and reports errors.
                        drop(ensure_sidecar(app, &app.state()));
                    }
                    Ok(())
                })
                .on_webview_ready(|view| {
                    if view.label() == "main" { webview_startup::mark("webview_ready"); }
                })
                .js_init_script(include_str!("../generated/webui-bridge.js").to_string())
                .build(),
        )
        .register_uri_scheme_protocol("webui", |context, request| {
            webui::serve(context.app_handle(), request)
        })
        .setup(|app| {
            webview_startup::mark("setup");
            app.state::<PendingPacks>().enqueue(std::env::args(), &std::env::current_dir()?);
            webui::setup(app)?;
            startup::show_developer_warning(app.handle());
            Ok(())
        })
        .on_page_load(move |webview, payload| {
            if webview.label() == "main" {
                match payload.event() {
                    tauri::webview::PageLoadEvent::Started => {
                        webview_startup::mark("navigation");
                        // New documents call the bridge while scripts are loading,
                        // before PageLoadEvent::Finished (including external modules).
                        if let Ok(mut state) = webview.state::<webui::WebUiState>().0.lock() {
                            state.switching = false;
                        }
                    }
                    tauri::webview::PageLoadEvent::Finished => {
                        webview_startup::mark("document_loaded");
                        if let Some(assets) = &warm { assets.finish(); }
                        if webview_startup::tracing() {
                            let _ = webview.eval_with_callback(
                                "(()=>{const n=performance.getEntriesByType('navigation')[0]; return [n.responseStart,n.responseEnd,n.domInteractive,n.domContentLoadedEventEnd].map(Math.round)})()",
                                |result| {
                                    if let Ok(values) = serde_json::from_str::<[u64; 4]>(&result) {
                                        eprintln!("[webview-navigation-ms] response_start response_end interactive dom_ready {values:?}");
                                    }
                                },
                            );
                        }
                        if !webview.state::<startup::Startup>().requires_developer_warning() {
                            standalone_pool::schedule_initial_prewarm(webview.app_handle().clone(), builtin);
                        }
                    }
                }
            }
        })
        .on_window_event(|window, event| {
            standalone_pool::handle_window_event(window, event);
            if window.label() == "main" {
                if matches!(event, tauri::WindowEvent::CloseRequested { .. })
                    && !window.state::<startup::Startup>().requires_developer_warning()
                {
                    // CloseRequested is the last reliable point at which the
                    // native client size is available. Saving again from
                    // Destroyed can observe a different transient client
                    // rectangle on Windows and overwrite the stable value.
                    let _ = window_geometry::save_main(window);
                }
                if matches!(event, tauri::WindowEvent::Destroyed) {
                    melody::close_children(window.app_handle());
                    standalone_pool::shutdown(window.app_handle());
                    // The recovery window must not keep a closed launcher alive.
                    if let Some(manager) = window.get_webview_window("webui-manager") {
                        let _ = manager.close();
                    }
                }
            }
        })
        .invoke_handler(tauri::generate_handler![
            take_pack_sources,
            launcher_request,
            open_instance_editor,
            open_resource_download,
            standalone_pool::standalone_pool_ready,
            open_runtime_debug,
            open_devtools,
            melody::open_melody_window,
            melody::configure_melody_host,
            melody::exit_melody_theme,
            melody::list_melody_backgrounds,
            melody::read_melody_background,
            melody::get_melody_appearance,
            melody::set_melody_appearance,
            melody::get_melody_settings,
            melody::set_melody_settings,
            melody::get_neo_ui_preferences,
            melody::set_neo_ui_preferences,
            appearance_media::appearance_media_root,
            appearance_media::list_appearance_media,
            appearance_media::import_appearance_media,
            appearance_media::migrate_appearance_media,
            appearance_media::remove_appearance_media,
            webui::webui_list,
            webui::webui_settings_get,
            webui::webui_settings_update,
            webui::webui_select,
            webui::webui_initialize,
            webui::webui_manager,
            webui::webui_open_folder
        ])
        .build(context)
        .expect("error while building Neo UI")
        .run(|app, event| {
            if let tauri::RunEvent::Exit = event {
                if let Some(state) = app.try_state::<AppState>() {
                    if let Ok(mut guard) = state.0.lock() {
                        // EOF releases just our session. The original child may now
                        // also own a Classic window or other attached clients.
                        drop(guard.take());
                    }
                }
            }
        });
}
