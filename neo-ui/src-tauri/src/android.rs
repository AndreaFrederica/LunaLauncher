// SPDX-License-Identifier: MPL-2.0
use serde_json::{json, Value};
use std::{collections::HashMap, path::PathBuf, time::Duration};
use tauri::{AppHandle, Emitter, Manager, State};
use tokio::{
    io::{AsyncBufReadExt, AsyncWriteExt, BufReader},
    net::UnixStream,
    sync::{mpsc, oneshot},
    time::{sleep, timeout},
};

type Reply = Result<Value, Value>;
struct Request {
    method: String,
    parameters: Value,
    reply: oneshot::Sender<Reply>,
}

fn error(message: impl ToString) -> Value {
    json!({"message": message.to_string()})
}

#[tauri::command]
async fn launcher_request(
    state: State<'_, mpsc::Sender<Request>>,
    method: String,
    parameters: Value,
) -> Reply {
    let (reply, response) = oneshot::channel();
    state
        .send(Request {
            method,
            parameters,
            reply,
        })
        .await
        .map_err(|_| error("Android backend stopped"))?;
    response
        .await
        .map_err(|_| error("Qt backend disconnected"))?
}

// A single session carries requests, nested interaction replies and unsolicited streams.
// Reconnect on the next request. Never retry a mutation after a write may have succeeded.
async fn serve(app: AppHandle, mut requests: mpsc::Receiver<Request>) {
    let mut id = 0u64;
    while let Some(first) = requests.recv().await {
        let path = match app.path().app_data_dir() {
            Ok(root) => root.join("files/luna-mcp.sock"),
            Err(e) => {
                let _ = first.reply.send(Err(error(e)));
                continue;
            }
        };
        let connect = async {
            loop {
                match UnixStream::connect(&path).await {
                    Ok(socket) => return Ok(socket),
                    Err(e)
                        if matches!(
                            e.kind(),
                            std::io::ErrorKind::NotFound | std::io::ErrorKind::ConnectionRefused
                        ) =>
                    {
                        sleep(Duration::from_millis(100)).await
                    }
                    Err(e) => return Err(error(e)),
                }
            }
        };
        let socket = match timeout(Duration::from_secs(30), connect).await {
            Ok(Ok(socket)) => socket,
            failed => {
                let failure = match failed {
                    Ok(Err(e)) => e,
                    _ => error("Qt service startup timed out"),
                };
                let _ = first.reply.send(Err(failure.clone()));
                while let Ok(req) = requests.try_recv() {
                    let _ = req.reply.send(Err(failure.clone()));
                }
                continue;
            }
        };
        let (read, mut write) = socket.into_split();
        let mut lines = BufReader::new(read).lines();
        let mut pending: HashMap<u64, oneshot::Sender<Reply>> = HashMap::new();
        let mut next = Some(first);
        loop {
            let request = if let Some(req) = next.take() {
                req
            } else {
                tokio::select! {
                    result = lines.next_line() => {
                        let Ok(Some(line)) = result else { break };
                        let Ok(mut msg) = serde_json::from_str::<Value>(&line) else { break };
                        if let Some(key) = msg["id"].as_u64() {
                            if let Some(reply) = pending.remove(&key) {
                                let value = if msg.get("error").is_some() { Err(msg["error"].take()) }
                                    else { msg.get_mut("result").map(Value::take).ok_or_else(|| error("Missing RPC result")) };
                                let _ = reply.send(value);
                            }
                        } else {
                            let event = match msg["method"].as_str() {
                                Some("launcher/event") => "launcher-event",
                                Some("launcher/stream") => "launcher-stream",
                                _ => continue,
                            };
                            let _ = app.emit(event, msg["params"].take());
                        }
                        continue;
                    }
                    item = requests.recv() => match item { Some(req) => req, None => return },
                }
            };
            if request.reply.is_closed() {
                continue;
            }
            id += 1;
            let mut frame = json!({"jsonrpc":"2.0","id":id,"method":request.method,"params":request.parameters}).to_string();
            if frame.len() > 4 * 1024 * 1024 {
                let _ = request.reply.send(Err(error("Request exceeds 4 MiB")));
                continue;
            }
            frame.push('\n');
            pending.insert(id, request.reply);
            if write.write_all(frame.as_bytes()).await.is_err() {
                break;
            }
        }
    }
}

fn preferences_path(app: &AppHandle) -> Result<PathBuf, String> {
    Ok(app
        .path()
        .app_data_dir()
        .map_err(|e| e.to_string())?
        .join("files/luna/webui/neo-ui-preferences.json"))
}

#[tauri::command]
fn get_neo_ui_preferences(app: AppHandle) -> Result<Option<Value>, String> {
    match std::fs::read(preferences_path(&app)?) {
        Ok(bytes) => serde_json::from_slice(&bytes)
            .map(Some)
            .map_err(|e| e.to_string()),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(e.to_string()),
    }
}

#[tauri::command]
fn set_neo_ui_preferences(
    app: AppHandle,
    preferences: serde_json::Map<String, Value>,
    write_id: Option<u32>,
) -> Result<(), String> {
    static LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());
    let _guard = LOCK.lock().map_err(|e| e.to_string())?;
    let path = preferences_path(&app)?;
    let parent = path.parent().ok_or("Missing preferences directory")?;
    std::fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    let mut stored = match get_neo_ui_preferences(app.clone())? {
        Some(Value::Object(map)) => map,
        _ => Default::default(),
    };
    stored.extend(preferences.clone());
    let mut file = tempfile::NamedTempFile::new_in(parent).map_err(|e| e.to_string())?;
    serde_json::to_writer(&mut file, &stored).map_err(|e| e.to_string())?;
    file.persist(path).map_err(|e| e.to_string())?;
    app.emit(
        "neo-ui-preferences-changed",
        json!({"source":"main","writeId":write_id,"preferences":preferences}),
    )
    .map_err(|e| e.to_string())
}

pub fn run() {
    let (tx, rx) = mpsc::channel::<Request>(128);
    tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .plugin(tauri_plugin_opener::init())
        .manage(tx)
        .setup(move |app| {
            tauri::async_runtime::spawn(serve(app.handle().clone(), rx));
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            launcher_request,
            get_neo_ui_preferences,
            set_neo_ui_preferences,
            crate::appearance_media::appearance_media_root,
            crate::appearance_media::list_appearance_media,
            crate::appearance_media::migrate_appearance_media,
            crate::appearance_media::remove_appearance_media
        ])
        .run(tauri::generate_context!())
        .expect("Android host");
}
