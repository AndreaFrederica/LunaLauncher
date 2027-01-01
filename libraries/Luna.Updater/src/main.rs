// SPDX-License-Identifier: GPL-3.0-only
#![cfg_attr(windows, windows_subsystem = "windows")]
mod catalog;
mod config;
mod install;
mod native;
mod ui;
use anyhow::{Context, Result, bail, ensure};
use catalog::{Catalog, Release, compare};
use config::{Config, VERSION};
use native::Engine;
use serde_json::{Value, json};
use std::{
    env,
    fs::{self, File},
    io::Write,
    path::Path,
    process::ExitCode,
    sync::{
        Arc, Mutex,
        atomic::{AtomicBool, Ordering},
        mpsc,
    },
    thread,
    time::Duration,
};

static DEBUG: AtomicBool = AtomicBool::new(false);
static LOG: Mutex<Option<File>> = Mutex::new(None);
fn log(text: &str) {
    if DEBUG.load(Ordering::Relaxed) {
        eprintln!("{text}")
    }
    if let Some(file) = LOG.lock().unwrap().as_mut() {
        let _ = writeln!(file, "{text}");
    }
}
#[derive(Debug, PartialEq)]
enum Action {
    Select(String),
    Pause(bool),
    Cancel,
}
struct Session {
    interactive: bool,
    zh: bool,
    messages: mpsc::Sender<Value>,
    cancel: AtomicBool,
    paused: AtomicBool,
    choice: Mutex<Option<String>>,
}
impl Session {
    fn cancelled(&self) -> bool {
        self.cancel.load(Ordering::Acquire)
    }
    fn paused(&self) -> bool {
        self.paused.load(Ordering::Acquire)
    }
    fn show(&self, mut state: Value) {
        if self.interactive {
            state["zh"] = self.zh.into();
            let _ = self.messages.send(state);
        }
    }
    fn wait(&self) {
        while !self.cancelled() {
            thread::sleep(Duration::from_millis(60))
        }
    }
    fn check(&self) -> Result<()> {
        ensure!(!self.cancelled(), "Cancelled");
        Ok(())
    }
    fn select(&self, rows: &[Release]) -> Result<usize> {
        ensure!(self.interactive, "--select-ui requires interactive mode");
        self.show(
            json!({"stage":"select","versions":rows.iter().map(|r|&r.tag).collect::<Vec<_>>()}),
        );
        loop {
            self.check()?;
            if let Some(tag) = self.choice.lock().unwrap().take() {
                return rows
                    .iter()
                    .position(|r| r.tag == tag)
                    .context("Unknown release");
            }
            thread::sleep(Duration::from_millis(50));
        }
    }
}
fn download(
    c: &Config,
    r: &Release,
    engine: &Engine,
    session: &Session,
    path: &Path,
) -> Result<()> {
    if install::verified(path, r)? {
        log("Verified cached package");
        return Ok(());
    }
    let spec = json!([{"localPath":path,"hash":r.hash,"expectedSize":r.size,"resumeId":&r.hash[..32],
        "sources":[{"url":r.url(c),"headers":{"User-Agent":format!("LunaLauncher-Updater/{VERSION}")}}],
        "slowTakeover":c.setting("LunaDownloadSlowTakeover","true")!="false","slowKiB":c.num("LunaDownloadSlowKiB",16),
        "skipProbe":c.setting("LunaDownloadSkipRangeProbe","false")=="true"}]);
    let mut failures = 0;
    loop {
        while session.paused() {
            session.check()?;
            thread::sleep(Duration::from_millis(100))
        }
        session.check()?;
        log(&format!(
            "luna_download_start_v2 {} attempt {}",
            r.asset,
            failures + 1
        ));
        match engine.transfer(spec.clone(), &r.tag, session) {
            Ok(true) => {
                ensure!(
                    install::verified(path, r)?,
                    "Package size or SHA-256 mismatch"
                );
                log(&format!("Verified {}", r.hash));
                return Ok(());
            }
            Ok(false) => continue,
            Err(e) => {
                session.check()?;
                failures += 1;
                if failures > c.num("NetworkRetryLimit", 2).clamp(0, 10) {
                    return Err(e);
                }
                log(&format!("Retrying: {e}"));
                for _ in 0..10 {
                    session.check()?;
                    thread::sleep(Duration::from_millis(100))
                }
            }
        }
    }
}
fn run(c: &Config, s: &Session) -> Result<u8> {
    log(&format!(
        "Updater proxy mode: \"{}\"",
        c.setting("ProxyType", "Default")
    ));
    log(&format!(
        "LunaLauncherUpdater {VERSION} {} {}",
        c.format, c.arch
    ));
    s.show(json!({"stage":"checking","version":c.current}));
    let engine = Engine::load(c)?;
    let mut rows = Catalog {
        cfg: c,
        engine: &engine,
        session: s,
    }
    .read()?;
    s.check()?;
    if c.has("json-releases") {
        println!(
            "{}",
            Value::Array(rows.iter().map(|r| r.describe(c)).collect())
        );
        return Ok(0);
    }
    if c.has("list") {
        for r in rows {
            println!("{} Version: {}", r.name, r.tag)
        }
        return Ok(0);
    }
    let latest = rows
        .iter()
        .max_by(|a, b| compare(&a.version, &b.version))
        .context("No compatible releases")?;
    if c.has("check-only") {
        if !compare(&latest.version, &c.current).is_gt() {
            return Ok(0);
        }
        println!(
            "Name: {}\nVersion: {}\nTimeStamp: {}\n{}",
            latest.name, latest.tag, latest.time, latest.notes
        );
        return Ok(100);
    }
    if !c.has("download-only") && !latest.allowed(c) {
        if c.has("install-version") {
            bail!(
                "The selected version requires --allow-downgrade or --force for same-version repair."
            )
        }
        if s.interactive {
            s.show(json!({"stage":"current","version":c.current}));
            s.wait();
        }
        return Ok(0);
    }
    let r = if c.has("select-ui") {
        rows.retain(|r| r.allowed(c));
        ensure!(!rows.is_empty(), "No eligible releases");
        &rows[s.select(&rows)?]
    } else {
        latest
    };
    ensure!(
        !c.has("asset") || c.value("asset") == r.asset,
        "Selected asset does not match the release manifest"
    );
    let dir = c.data.join("cache/updates").join(&r.hash);
    fs::create_dir_all(&dir)?;
    let lease = File::options()
        .read(true)
        .write(true)
        .create(true)
        .truncate(false)
        .open(dir.join("download.lock"))?;
    lease.try_lock().context("Another update is active")?;
    let path = dir.join(&r.asset);
    download(c, r, &engine, s, &path)?;
    drop(engine);
    s.check()?;
    if c.has("download-only") {
        println!("{}", path.display());
        return Ok(0);
    }
    s.show(json!({"stage":"install","version":r.tag}));
    fs::write(c.data.join(".prism_launcher_update.changelog"), &r.notes)?;
    install::apply(c, r, &path)?;
    Ok(0)
}
fn worker(c: Config, s: &Session) -> u8 {
    let result = match run(&c, s) {
        Ok(code) => code,
        Err(_) if s.cancelled() => 2,
        Err(err) => {
            let prefix = if s.interactive {
                "Update failed"
            } else {
                "Update check failed"
            };
            let text = format!("{prefix}: {err:#}").replace(['\r', '\n'], " ");
            log(&text);
            if !c.has("debug") {
                eprintln!("{text}")
            }
            if s.interactive {
                let _ = fs::write(c.data.join(".prism_launcher_update.fail"), &text);
                s.show(json!({"stage":"error","version":c.current,"message":text}));
                s.wait()
            }
            1
        }
    };
    s.show(json!({"stage":"exit"}));
    result
}
fn start() -> Result<u8> {
    if env::args().any(|a| matches!(a.as_str(), "--version" | "-v")) {
        println!("LunaLauncherUpdater {VERSION}");
        return Ok(0);
    }
    if env::args().any(|a| matches!(a.as_str(), "--help" | "-h")) {
        println!(
            "LunaLauncherUpdater [--dir PATH] [--check-only|--list|--json-releases|--select-ui|--download-only] [--pre-release] [--install-version TAG] [--asset NAME] [--force] [--allow-downgrade] [--headless]"
        );
        return Ok(0);
    }
    let c = Config::parse()?;
    DEBUG.store(c.has("debug"), Ordering::Relaxed);
    let logs = c.data.join("logs");
    fs::create_dir_all(&logs)?;
    *LOG.lock().unwrap() = File::create(logs.join(if c.has("check-only") {
        "LunaLauncherUpdater-CheckOnly-0.log"
    } else {
        "LunaLauncherUpdater-0.log"
    }))
    .ok();
    let (messages, rx) = mpsc::channel();
    let s = Arc::new(Session {
        interactive: c.interactive(),
        zh: c.zh,
        messages,
        cancel: AtomicBool::new(false),
        paused: AtomicBool::new(false),
        choice: Mutex::new(None),
    });
    if !s.interactive {
        return Ok(worker(c, &s));
    }
    let (actions, events) = mpsc::channel();
    let controls = s.clone();
    thread::spawn(move || {
        for event in events {
            match event {
                Action::Cancel => break,
                Action::Pause(on) => controls.paused.store(on, Ordering::Release),
                Action::Select(tag) => *controls.choice.lock().unwrap() = Some(tag),
            }
        }
        controls.cancel.store(true, Ordering::Release);
    });
    let work = s.clone();
    let task = thread::spawn(move || worker(c, &work));
    let result = ui::run(rx, actions);
    s.cancel.store(true, Ordering::Release);
    let code = task
        .join()
        .map_err(|_| anyhow::anyhow!("Updater worker failed"))?;
    result.map_err(|e| anyhow::anyhow!("Cannot open update UI: {e}"))?;
    Ok(code)
}
fn main() -> ExitCode {
    match start() {
        Ok(code) => code.into(),
        Err(e) => {
            eprintln!("Update check failed: {e:#}");
            ExitCode::FAILURE
        }
    }
}
