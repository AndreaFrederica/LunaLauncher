// SPDX-License-Identifier: MPL-2.0
//! Windows WebView2 startup. Keep the original asset provider for all misses,
//! CSP hashes and reloads. Never wait for the warmup thread on the UI thread.
use std::{
    borrow::Cow,
    collections::HashMap,
    sync::{Arc, Mutex, OnceLock},
    time::Instant,
};
use tauri::{
    utils::assets::{AssetKey, AssetsIter, CspHash},
    Assets, Context, Wry,
};

static HOME_ICONS: OnceLock<()> = OnceLock::new();

pub fn home_icons_loaded() -> bool {
    HOME_ICONS.get().is_some()
}

pub fn note_icons() {
    HOME_ICONS.get_or_init(|| mark("icons_received"));
}

static CLOCK: OnceLock<Option<Instant>> = OnceLock::new();

pub fn mark(stage: &str) {
    if let Some(start) = CLOCK.get_or_init(|| {
        (std::env::var("LUNA_WEBVIEW_TIMING").as_deref() == Ok("1")).then(Instant::now)
    }) {
        eprintln!("[webview-startup] {stage} {}", start.elapsed().as_micros());
    }
}

pub fn tracing() -> bool {
    matches!(CLOCK.get(), Some(Some(_)))
}

#[derive(Default)]
struct FirstLoad {
    done: bool,
    ready: HashMap<String, Vec<u8>>,
}

#[derive(Clone)]
pub struct WarmAssets {
    original: Arc<dyn Assets<Wry>>,
    first: Arc<Mutex<FirstLoad>>,
}

pub fn prepare(
    mut context: Context<Wry>,
    default_home: bool,
) -> (Context<Wry>, Option<WarmAssets>) {
    if !cfg!(windows)
        || tauri::is_dev()
        || !default_home
        || !context.config().app.windows.iter().any(|w| {
            w.label == "main" && matches!(&w.url, tauri::WebviewUrl::App(path) if path == std::path::Path::new("index.html"))
        })
        || std::env::var_os("LUNA_SKIP_WEBVIEW_WARMUP").is_some()
    {
        return (context, None);
    }
    let assets = WarmAssets {
        original: context.assets.into(),
        first: Default::default(),
    };
    context.assets = Box::new(assets.clone());
    (context, Some(assets))
}

impl WarmAssets {
    pub fn start(&self) {
        let assets = self.clone();
        let _ = std::thread::Builder::new()
            .name("webview-assets".into())
            .spawn(move || {
                let mut remaining = 3 * 1024 * 1024;
                let mut hints = String::new();
                for (name, _) in assets.original.iter() {
                    let Some(file) = name.strip_prefix("/assets/") else {
                        continue;
                    };
                    if !(file.ends_with(".js") || file.ends_with(".css"))
                        || !["index-", "neo-root-", "neo-home-", "rolldown-runtime-"]
                            .iter()
                            .any(|p| file.starts_with(p))
                    {
                        continue;
                    }
                    let Some(bytes) = assets.original.get(&AssetKey::from(name.as_ref())) else {
                        continue;
                    };
                    let Ok(mut first) = assets.first.lock() else {
                        return;
                    };
                    if first.done || bytes.len() > remaining {
                        break;
                    }
                    remaining -= bytes.len();
                    // Only hint the lazy home chunk. Vite still decides when
                    // to execute the module and apply its stylesheet.
                    if file.starts_with("neo-home-")
                        && file
                            .bytes()
                            .all(|c| c.is_ascii_alphanumeric() || b"-_.".contains(&c))
                    {
                        let rel = if file.ends_with(".js") {
                            "modulepreload"
                        } else {
                            "preload as=style"
                        };
                        hints.push_str(&format!(r#"<link rel={rel} crossorigin href="{name}">"#));
                    }
                    first.ready.insert(name.into_owned(), bytes.into_owned());
                }
                // Only the first index response is modified. Reloads and
                // secondary windows continue to use the original document.
                if !hints.is_empty() {
                    if let Some(bytes) = assets.original.get(&AssetKey::from("/index.html")) {
                        if let Ok(html) = std::str::from_utf8(&bytes) {
                            if let Ok(mut first) = assets.first.lock() {
                                if !first.done && html.len() + hints.len() <= remaining {
                                    first.ready.insert(
                                        "/index.html".into(),
                                        html.replacen("</head>", &(hints + "</head>"), 1)
                                            .into_bytes(),
                                    );
                                }
                            }
                        }
                    }
                }
                mark("assets_prepared");
            });
    }

    pub fn finish(&self) {
        if let Ok(mut first) = self.first.lock() {
            first.done = true;
            first.ready.clear();
        }
    }
}

impl Assets<Wry> for WarmAssets {
    fn setup(&self, app: &tauri::App<Wry>) {
        self.original.setup(app);
    }
    fn get(&self, key: &AssetKey) -> Option<Cow<'_, [u8]>> {
        if let Some(data) = self
            .first
            .try_lock()
            .ok()
            .and_then(|mut first| first.ready.remove(key.as_ref()))
        {
            mark("asset_hit");
            return Some(Cow::Owned(data));
        }
        self.original.get(key)
    }
    fn iter(&self) -> Box<AssetsIter<'_>> {
        self.original.iter()
    }
    fn csp_hashes(&self, path: &AssetKey) -> Box<dyn Iterator<Item = CspHash<'_>> + '_> {
        self.original.csp_hashes(path)
    }
}
