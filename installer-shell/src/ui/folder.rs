use luna_installer_shell::i18n::{self, Language};
use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, Receiver, TryRecvError};
use std::thread;
use std::time::Duration;

type Entries = io::Result<Vec<PathBuf>>;

enum Listing {
    Loading(Receiver<Entries>),
    Ready(Vec<PathBuf>),
    Failed(String),
}

pub(super) struct FolderPicker {
    language: Language,
    // None represents the drive list, which cannot itself be selected.
    location: Option<PathBuf>,
    history: Vec<Option<PathBuf>>,
    address: String,
    listing: Listing,
    setup: bool,
}

impl FolderPicker {
    pub(super) fn new(current: &str, language: Language) -> Self {
        Self::picker(current, language, false)
    }
    pub(super) fn setup(current: &str, language: Language) -> Self {
        Self::picker(current, language, true)
    }
    fn picker(current: &str, language: Language, setup: bool) -> Self {
        let location = parse_address(current);
        Self {
            language,
            address: display_address(location.as_deref()),
            listing: Listing::start(location.clone(), setup),
            setup,
            location,
            history: Vec::new(),
        }
    }

    pub(super) fn draw(&mut self, ui: &mut cpui::Ui<'_>) -> Option<Option<PathBuf>> {
        self.listing.poll(ui);
        let language = self.language;
        let tr = |key: &str| i18n::text(language, key);
        let mut next = None;
        let mut back = false;
        let mut result = None;
        ui.column().fill().p(24).gap(12).children(|ui| {
            ui.heading(tr(if self.setup { "repair.pick" } else { "folder.title" }));
            ui.row().w_fill().gap(8).children(|ui| {
                back = ui
                    .button(tr("folder.back"))
                    .outline()
                    .disabled(self.history.is_empty())
                    .clicked();
                if ui
                    .button(tr("folder.up"))
                    .outline()
                    .disabled(self.location.is_none())
                    .clicked()
                {
                    next = Some(
                        self.location
                            .as_deref()
                            .and_then(Path::parent)
                            .map(Path::to_owned),
                    );
                }
                if ui.button(tr("folder.drives")).outline().clicked() {
                    next = Some(None);
                }
                if ui.button(tr("folder.refresh")).ghost().clicked() {
                    next = Some(self.location.clone());
                }
            });
            ui.row().w_fill().gap(8).children(|ui| {
                let enter = ui
                    .text_input(&mut self.address)
                    .w_fill()
                    .placeholder(tr("folder.placeholder"))
                    .submitted();
                if ui.button(tr("folder.paste")).outline().clicked()
                    && let Some(text) = ui.clipboard_text()
                {
                    self.address = text.trim().to_owned();
                }
                if ui.button(tr("folder.go")).outline().clicked() || enter {
                    let address = parse_address(&self.address);
                    if self.setup && address.as_ref().is_some_and(|p|p.extension().is_some_and(|e|e.eq_ignore_ascii_case("exe"))) {
                        result = Some(address);
                    } else { next = Some(address); }
                }
            });
            ui.separator();
            match &self.listing {
                Listing::Ready(paths) if !paths.is_empty() => {
                    ui.key(&self.location, |ui| {
                        ui.list(paths.len())
                            .row_height(40)
                            .fill()
                            .show(|ui, index| {
                                let path = &paths[index];
                                let name = path.file_name().unwrap_or_else(|| path.as_os_str());
                                if ui.button(name.to_string_lossy()).ghost().w_fill().clicked() {
                                    if self.setup && path.extension().is_some_and(|e|e.eq_ignore_ascii_case("exe")) && path.is_file() {
                                        result = Some(Some(path.clone()));
                                    } else { next = Some(Some(path.clone())); }
                                }
                            });
                    });
                }
                status => {
                    match status {
                        Listing::Loading(_) => {
                            ui.text(tr("folder.loading")).muted();
                        }
                        Listing::Failed(error) => {
                            ui.text(tr("folder.error"));
                            ui.text(error).muted();
                        }
                        Listing::Ready(_) => {
                            ui.text(tr("folder.empty")).muted();
                        }
                    }
                    ui.spacer();
                }
            }
            ui.separator();
            ui.row().w_fill().gap(8).justify_end().children(|ui| {
                if ui.button(tr("folder.cancel")).outline().clicked() {
                    result = Some(None);
                }
                // Never return the previous directory while a pasted path is uncommitted.
                let valid = self.location.is_some()
                    && matches!(self.listing, Listing::Ready(_))
                    && self.address == display_address(self.location.as_deref());
                if !self.setup && ui
                    .button(tr("folder.select"))
                    .primary()
                    .disabled(!valid)
                    .clicked()
                {
                    result = Some(self.location.clone());
                }
            });
        });
        if back {
            next = self.history.pop();
        }
        if let Some(location) = next {
            if !back && location != self.location {
                self.history.push(self.location.take());
            }
            self.address = display_address(location.as_deref());
            // Dropping the previous receiver discards late results without waiting for I/O.
            self.listing = Listing::start(location.clone(), self.setup);
            self.location = location;
            ui.request_repaint();
        }
        result
    }
}

fn display_address(location: Option<&Path>) -> String {
    location
        .map(|path| path.display().to_string())
        .unwrap_or_default()
}

fn parse_address(text: &str) -> Option<PathBuf> {
    let text = text.trim().trim_matches('"');
    if text.is_empty() {
        return None;
    }
    #[cfg(windows)]
    if text.len() == 2 && text.as_bytes()[0].is_ascii_alphabetic() && text.ends_with(':') {
        return Some(PathBuf::from(format!("{text}\\")));
    }
    Some(PathBuf::from(text))
}

impl Listing {
    fn start(location: Option<PathBuf>, setup: bool) -> Self {
        let (tx, rx) = mpsc::channel();
        match thread::Builder::new().spawn(move || {
            let entries = match location {
                Some(path) => subfolders(&path, setup),
                None => roots(),
            };
            let _ = tx.send(entries);
        }) {
            Ok(_) => Self::Loading(rx),
            Err(error) => Self::Failed(error.to_string()),
        }
    }

    fn poll(&mut self, ui: &mut cpui::Ui<'_>) {
        let Self::Loading(rx) = self else { return };
        match rx.try_recv() {
            Ok(Ok(paths)) => *self = Self::Ready(paths),
            Ok(Err(error)) => *self = Self::Failed(error.to_string()),
            Err(TryRecvError::Empty) => ui.request_repaint_after(Duration::from_millis(40)),
            Err(TryRecvError::Disconnected) => {
                *self = Self::Failed(io::ErrorKind::Interrupted.to_string())
            }
        }
    }
}

fn subfolders(path: &Path, setup: bool) -> Entries {
    let mut folders = Vec::new();
    for entry in fs::read_dir(path)? {
        let entry = entry?;
        let Ok(kind) = entry.file_type() else {
            continue;
        };
        if kind.is_dir() || (kind.is_symlink() && entry.path().is_dir()) || (setup && kind.is_file() && entry.path().extension().is_some_and(|e|e.eq_ignore_ascii_case("exe"))) {
            folders.push(entry.path());
        }
    }
    folders.sort_by_cached_key(|path| {
        path.file_name()
            .unwrap_or_default()
            .to_string_lossy()
            .to_lowercase()
    });
    Ok(folders)
}

#[cfg(windows)]
fn roots() -> Entries {
    // Query the drive mask without opening removable media or network shares.
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GetLogicalDrives() -> u32;
    }
    // SAFETY: GetLogicalDrives takes no arguments and has no caller preconditions.
    let mask = unsafe { GetLogicalDrives() };
    if mask == 0 {
        return Err(io::Error::last_os_error());
    }
    Ok((b'A'..=b'Z')
        .filter(|letter| mask & (1 << (*letter - b'A')) != 0)
        .map(|letter| PathBuf::from(format!("{}:\\", char::from(letter))))
        .collect())
}

#[cfg(not(windows))]
fn roots() -> Entries {
    Ok(vec![PathBuf::from("/")])
}
