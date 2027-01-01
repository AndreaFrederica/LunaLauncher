// SPDX-License-Identifier: GPL-3.0-only
//! The same C ABI used by launcher/net/LunaDownloadLibrary.cpp.
use crate::{
    Session,
    config::{Config, LIB, VERSION},
    log,
};
use anyhow::{Context, Result, bail, ensure};
use libloading::Library;
use serde_json::{Value, json};
use std::{
    ffi::{CStr, CString, c_char},
    sync::atomic::{AtomicBool, Ordering},
    thread,
    time::{Duration, Instant},
};

type Str = *const c_char;
type Start = unsafe extern "C" fn(Str) -> i32;
type End = unsafe extern "C" fn(i32);
type Text = unsafe extern "C" fn(i32) -> Str;
struct Handle {
    id: i32,
    release: End,
}
impl Drop for Handle {
    fn drop(&mut self) {
        unsafe { (self.release)(self.id) }
    }
}
pub struct Engine {
    http: Start,
    read: unsafe extern "C" fn(i32, *mut u8, i32, *mut Str) -> i32,
    release_http: End,
    download: Start,
    state: unsafe extern "C" fn(i32) -> i32,
    detail: Text,
    error: Text,
    abort: End,
    release: End,
    free: unsafe extern "C" fn(Str),
    shutdown: unsafe extern "C" fn(),
}
impl Drop for Engine {
    fn drop(&mut self) {
        unsafe { (self.shutdown)() }
    }
}
impl Engine {
    pub fn load(cfg: &Config) -> Result<Self> {
        let mode = cfg.setting("ProxyType", "Default");
        let host = cfg.setting("ProxyAddr", cfg.setting("ProxyHostName", "127.0.0.1"));
        let port = cfg.setting("ProxyPort", "8080").parse::<i32>().unwrap_or(0);
        if matches!(mode.to_ascii_uppercase().as_str(), "HTTP" | "SOCKS5") {
            ensure!(
                !host.trim().is_empty() && (1..=65535).contains(&port),
                "Invalid launcher proxy address or port."
            )
        }
        let user = CString::new(cfg.setting("ProxyUser", cfg.setting("ProxyUsername", "")))?;
        let password = CString::new(cfg.setting("ProxyPass", cfg.setting("ProxyPassword", "")))?;
        let (mode, host) = (CString::new(mode)?, CString::new(host)?);
        // NativeAOT libraries cannot be unloaded. Resolve only from the executable directory,
        // retain this one mapping for process lifetime and release individual tasks separately.
        let path = cfg.bin.join(LIB);
        unsafe {
            let lib = Box::leak(Box::new(
                Library::new(&path).with_context(|| format!("Cannot load {}", path.display()))?,
            ));
            macro_rules! sym {
                ($name:literal) => {
                    *lib.get(concat!($name, "\0").as_bytes()).context($name)?
                };
            }
            let init: unsafe extern "C" fn() -> i32 = sym!("luna_download_init");
            let proxy: unsafe extern "C" fn(Str, Str, i32, Str, Str) =
                sym!("luna_download_set_proxy");
            let threads: End = sym!("luna_download_set_thread_limit");
            let chunks: End = sym!("luna_download_set_chunk_limit");
            let smart: End = sym!("luna_download_set_smart_concurrency");
            let speed: unsafe extern "C" fn(i64) = sym!("luna_download_set_speed_limit");
            ensure!(init() == 0, "Luna.Download initialization failed");
            proxy(
                mode.as_ptr(),
                host.as_ptr(),
                port,
                user.as_ptr(),
                password.as_ptr(),
            );
            threads(cfg.num("LunaDownloadThreadLimit", 8));
            chunks(cfg.num("LunaDownloadChunkLimit", 4));
            smart((cfg.setting("LunaDownloadSmartConcurrency", "false") == "true") as i32);
            speed(i64::from(cfg.num("LunaDownloadSpeedLimitKBps", 0)) * 1024);
            Ok(Self {
                http: sym!("luna_http_start"),
                read: sym!("luna_http_read"),
                release_http: sym!("luna_http_release"),
                download: sym!("luna_download_start_v2"),
                state: sym!("luna_download_get_state"),
                detail: sym!("luna_download_get_progress_detail"),
                error: sym!("luna_download_get_error"),
                abort: sym!("luna_download_abort"),
                release: sym!("luna_download_release"),
                free: sym!("luna_free_string"),
                shutdown: sym!("luna_download_shutdown"),
            })
        }
    }
    fn take(&self, ptr: Str) -> String {
        if ptr.is_null() {
            return String::new();
        }
        unsafe {
            let s = CStr::from_ptr(ptr).to_string_lossy().into_owned();
            (self.free)(ptr);
            s
        }
    }
    fn start(func: Start, release: End, spec: Value) -> Result<Handle> {
        let json = CString::new(spec.to_string())?;
        let id = unsafe { func(json.as_ptr()) };
        ensure!(id > 0, "Luna.Download rejected task");
        Ok(Handle { id, release })
    }
    pub fn get(
        &self,
        url: &str,
        limit: usize,
        follow: bool,
        cancel: &AtomicBool,
    ) -> Result<(Value, String)> {
        if !follow || !url.contains("/download/") {
            log(&format!("GitHub Web GET {url}"));
        } else {
            log(&format!("Manifest GET {url}"));
        }
        let task = Self::start(
            self.http,
            self.release_http,
            json!({"url":url,"timeout":15000,"followRedirects":follow,
            "headers":{"User-Agent":format!("LunaLauncher-Updater/{VERSION}"),"Accept-Language":"en-US"}}),
        )?;
        let mut buf = vec![0u8; 65536];
        let mut data = Vec::new();
        let mut meta = Value::Null;
        let start = Instant::now();
        loop {
            ensure!(!cancel.load(Ordering::Acquire), "Cancelled");
            ensure!(
                start.elapsed() < Duration::from_secs(25),
                "Release request timed out"
            );
            let mut ptr = std::ptr::null();
            match unsafe { (self.read)(task.id, buf.as_mut_ptr(), buf.len() as i32, &mut ptr) } {
                -4 => meta = serde_json::from_str(&self.take(ptr))?,
                -1 => return Ok((meta, String::from_utf8(data)?)),
                -2 => bail!("Release request timed out"),
                0 => thread::sleep(Duration::from_millis(15)),
                n if n > 0 && n <= 65536 => {
                    ensure!(
                        data.len() + n as usize <= limit,
                        "Release response too large"
                    );
                    data.extend_from_slice(&buf[..n as usize]);
                }
                _ => bail!(
                    "Luna.Download HTTP request failed. Check your network and proxy settings."
                ),
            }
        }
    }
    pub fn transfer(&self, spec: Value, tag: &str, session: &Session) -> Result<bool> {
        let task = Self::start(self.download, self.release, spec)?;
        let mut interrupted = false;
        loop {
            if !interrupted && (session.cancelled() || session.paused()) {
                unsafe { (self.abort)(task.id) };
                interrupted = true;
            }
            let state = unsafe { (self.state)(task.id) };
            match state {
                0 => {
                    if session.interactive && !interrupted {
                        let raw = self.take(unsafe { (self.detail)(task.id) });
                        if let Ok(v) = serde_json::from_str::<Value>(&raw) {
                            let f = &v["files"][0];
                            session.show(json!({"stage":"download","version":tag,"done":f["downloaded"],"total":f["totalSize"],"speed":f["speed"],"threads":f["threads"]}));
                        }
                    }
                }
                1 => return Ok(true),
                3 if interrupted => return Ok(false),
                _ => {
                    let err = self.take(unsafe { (self.error)(task.id) });
                    bail!("Luna.Download failed ({state}): {err}")
                }
            }
            thread::sleep(Duration::from_millis(120));
        }
    }
}
