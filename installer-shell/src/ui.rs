use crate::app::{
    InstallMessage, LauncherSetup, extract_only_with_progress, install_with_progress,
};
use crate::{default_install_dir, vanilla_install_directory};
use anyhow::{Context, Result};
use config::{EntryPoint, InstanceLayoutMode as Layout};
use cpui::{App, Bitmap, Color, Options, Theme, Ui};
use i18n::Language;
use luna_installer_shell::{archive, config, i18n, platform, sfx::PayloadSource};
use std::{
    path::{Path, PathBuf},
    sync::mpsc,
    time::Duration,
};
mod folder;
#[cfg(windows)]
mod upkeep;
mod uninstall_window;
pub(crate) use uninstall_window::run_uninstall;
#[cfg(windows)]
mod update_window;
#[cfg(windows)]
pub(crate) use update_window::*;
#[cfg(not(windows))]
#[derive(Debug)]
pub(crate) struct UpdateFailureShown;
#[cfg(not(windows))]
impl std::fmt::Display for UpdateFailureShown {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("Update failed")
    }
}
#[cfg(not(windows))]
pub(crate) fn show_error(error: &str) {
    eprintln!("{error}")
}

fn options(title: &str) -> Options {
    let options = Options::new(title).themes(
        Theme::light().with_accent(Color::hex(0x2463c9)),
        Theme::dark().with_accent(Color::hex(0x93c5fd)),
    );
    match Bitmap::from_png(include_bytes!(
        "../../launcher/exresources/icons/lunalauncher.png"
    )) {
        Ok(icon) => options.icon(icon),
        Err(_) => options,
    }
}
fn run(title: &str, app: impl App + 'static) -> Result<()> {
    cpui::run(options(title).size(760, 620).min_size(620, 480), app)
        .map_err(|e| anyhow::anyhow!("{e}"))
}
fn header(ui: &mut Ui, language: &mut Language) {
    ui.row().w_fill().gap(12).children(|ui| {
        ui.title("LunaLauncher");
        ui.spacer();
        let lang = *language;
        if ui
            .button(i18n::text(lang, "language.switch"))
            .outline()
            .clicked()
        {
            *language = if lang == Language::SimplifiedChinese {
                Language::English
            } else {
                Language::SimplifiedChinese
            };
        }
    });
    ui.separator();
}
fn launch_choices(
    ui: &mut Ui,
    dir: &Path,
    monitor: Option<platform::LaunchMonitor>,
    lang: Language,
    status: &mut String,
    data: Option<&Path>,
) {
    ui.heading(i18n::text(lang, "launch.choose"));
    ui.text(display_path(dir)).w_fill().muted().selectable();
    for (entry, name) in [
        (EntryPoint::Classic, "Classic UI"),
        (EntryPoint::Neo, "NeoUI"),
    ] {
        if ui.button(name).w_fill().large().outline().clicked() {
            let result = if let Some(data) = data {
                luna_installer_shell::update::restart_launcher(dir, Some(entry), Some(data))
            } else {
                platform::launch_with_monitor(dir, entry, monitor)
            };
            match result {
                Ok(()) => ui.quit(),
                Err(e) => *status = format!("{e:#}"),
            }
        }
    }
    if !status.is_empty() {
        ui.text(&*status);
    }
}
struct Chooser {
    #[cfg(windows)]
    upkeep: upkeep::Page,
    dir: PathBuf,
    monitor: Option<platform::LaunchMonitor>,
    data: Option<PathBuf>,
    language: Language,
    status: String,
}
impl App for Chooser {
    #[cfg(windows)]
    fn close_requested(&mut self, window: cpui::Window) -> bool { self.upkeep.can_close(window) }
    fn ui(&mut self, ui: &mut Ui) {
        #[cfg(windows)]
        if self.upkeep.draw(ui, &self.dir, &mut self.language) { return; }
        ui.column().fill().p(24).gap(14).children(|ui| {
            header(ui, &mut self.language);
            ui.scroll().fill().children(|ui| {
                ui.column().w_fill().gap(14).children(|ui| {
                    launch_choices(
                        ui,
                        &self.dir,
                        self.monitor,
                        self.language,
                        &mut self.status,
                        self.data.as_deref(),
                    );
                });
            });
            ui.separator();
            ui.row().w_fill().gap(8).children(|ui| {
                #[cfg(windows)]
                self.upkeep.actions(ui, &self.dir, self.language);
                ui.spacer();
                if ui
                    .button(i18n::text(self.language, "common.close"))
                    .outline()
                    .clicked()
                {
                    ui.quit();
                }
            });
        });
    }
}
pub(crate) fn run_launch_chooser(
    dir: PathBuf,
    monitor: Option<platform::LaunchMonitor>,
) -> Result<()> {
    cpui::run(
        options("LunaLauncher").size(640, 480).min_size(460, 320),
        Chooser {
            #[cfg(windows)]
            upkeep: Default::default(),
            data: None,
            dir,
            monitor,
            language: Language::detect(),
            status: String::new(),
        },
    )
    .map_err(|e| anyhow::anyhow!("{e}"))
}
#[derive(Clone, Copy)]
enum Field {
    Program,
    Data,
    Store,
    Archive,
    #[cfg(windows)]
    Update,
}

fn system_data_directory() -> String {
    directories::BaseDirs::new()
        .map(|dirs| dirs.config_dir().join("LunaLauncher").display().to_string())
        .unwrap_or_else(|| "LunaLauncher data".to_owned())
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum InstallerScreen {
    Home,
    WizardUi,
    WizardMethod,
    WizardLocation,
    WizardData,
    WizardShortcuts,
    WizardReview,
    Extracting,
    ArchiveViewer,
    LaunchChoice,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum InstallMethod {
    Mmc,
    Vanilla,
    Custom,
    ExtractOnly,
}

#[cfg(windows)]
enum Maintenance {
    Checking(std::thread::JoinHandle<Result<crate::upgrade_prompt::Offer>>),
    Update(Box<update_window::Confirmation>),
    Uninstall(uninstall_window::UninstallWindow),
}
struct InstallerApp {
    source: PayloadSource,
    entries: Vec<String>,
    entries_error: Option<String>,
    screen: InstallerScreen,
    #[cfg(windows)]
    chooser: Option<Chooser>,
    install_method: InstallMethod,
    destination: String,
    extract_destination: String,
    search: String,

    status: String,
    entry_point: config::EntryPoint,
    desktop_shortcuts: bool,
    start_menu_shortcuts: bool,
    add_to_path: bool,
    instance_layout: config::InstanceLayoutMode,
    portable_mode: bool,
    data_directory: String,
    register_instance_store: bool,
    instance_store_path: String,
    migration: Option<luna_installer_shell::migration::Plan>,
    migration_source: String,
    migration_confirmed: bool,
    instance_store_format: config::InstanceStoreFormat,
    install_receiver: Option<mpsc::Receiver<InstallMessage>>,
    launch_after: bool,
    #[cfg(windows)]
    update_installations: Option<Vec<crate::upgrade_prompt::Installation>>,
    #[cfg(windows)]
    maintenance: Option<Maintenance>,
    installing: bool,
    extracting_only: bool,
    install_progress: f32,
    completed_files: Option<usize>,
    install_log: String,
    language: i18n::Language,
    launch_monitor: Option<platform::LaunchMonitor>,
    picker: Option<(Field, folder::FolderPicker)>,
    previews: [Bitmap; 2],
    details: bool,
}
use InstallerScreen::*;
pub(crate) fn run_installer(
    source: PayloadSource,
    launch_after: bool,
    destination: Option<PathBuf>,
) -> Result<()> {
    run(
        i18n::text(Language::detect(), "setup.title"),
        InstallerApp::new(source, launch_after, destination),
    )
}
impl InstallerApp {
    fn new(source: PayloadSource, launch_after: bool, destination: Option<PathBuf>) -> Self {
        let destination = destination
            .map(|path| path.display().to_string())
            .unwrap_or_else(default_install_dir);
        let extract_destination = format!("{}-extracted", destination);
        let default_instance_store_path = destination.clone();
        let (entries, entries_error) = match archive::list(&source) {
            Ok(entries) => (entries, None),
            Err(error) => (Vec::new(), Some(format!("{error:#}"))),
        };
        Self {
            source,
            entries,
            entries_error,
            screen: Home,
            #[cfg(windows)]
            chooser: None,
            install_method: InstallMethod::Mmc,
            destination,
            extract_destination,
            search: String::new(),

            status: String::new(),
            entry_point: config::EntryPoint::default(),
            desktop_shortcuts: false,
            start_menu_shortcuts: true,
            add_to_path: false,
            instance_layout: config::InstanceLayoutMode::default(),
            portable_mode: false,
            data_directory: system_data_directory(),
            register_instance_store: false,
            instance_store_path: default_instance_store_path,
            instance_store_format: config::InstanceStoreFormat::default(),
            migration: None,
            migration_source: String::new(),
            migration_confirmed: false,
            install_receiver: None,
            launch_after,
            #[cfg(windows)]
            update_installations: Some(crate::upgrade_prompt::discover_installations()),
            #[cfg(windows)]
            maintenance: None,
            installing: false,
            extracting_only: false,
            install_progress: 0.0,
            completed_files: None,
            install_log: String::new(),
            language: i18n::Language::detect(),
            launch_monitor: None,
            picker: None,
            details: false,
            previews: [
                Bitmap::from_png(include_bytes!("../resources/preview-classicui.png")).unwrap(),
                Bitmap::from_png(include_bytes!("../resources/preview-neoui.png")).unwrap(),
            ],
        }
    }
    fn poll_install(&mut self, context: &mut Ui) {
        let Some(receiver) = self.install_receiver.take() else {
            return;
        };
        let mut keep_receiver = true;
        while keep_receiver {
            let message = match receiver.try_recv() {
                Ok(message) => message,
                Err(mpsc::TryRecvError::Empty) => break,
                Err(mpsc::TryRecvError::Disconnected) => InstallMessage::Finished(Err(
                    "Worker stopped before reporting completion".into(),
                )),
            };
            match message {
                InstallMessage::Progress { fraction, text } => {
                    self.install_progress = fraction.clamp(0.0, 1.0);
                    if !self.install_log.is_empty() {
                        self.install_log.push('\n');
                    }
                    self.install_log.push_str(&text);
                }
                InstallMessage::Finished(result) => {
                    self.installing = false;
                    keep_receiver = false;
                    match result {
                        Ok(count) => {
                            self.completed_files = Some(count);
                            self.install_progress = 1.0;
                            if !self.extracting_only
                                && self.launch_after
                                && self.entry_point == config::EntryPoint::Both
                            {
                                self.screen = InstallerScreen::LaunchChoice;
                            }
                        }
                        Err(error) => self.status = error,
                    }
                }
            }
        }
        if keep_receiver {
            self.install_receiver = Some(receiver);
            context.request_repaint_after(Duration::from_millis(50));
        }
    }
    fn supports_user_path(&self) -> bool {
        self.install_method != InstallMethod::ExtractOnly
            && self.instance_layout != config::InstanceLayoutMode::Vanilla
            && (self.instance_layout == config::InstanceLayoutMode::Mmc || !self.portable_mode)
    }

    fn effective_data_directory(&self) -> PathBuf {
        if self.instance_layout == config::InstanceLayoutMode::Vanilla || self.portable_mode {
            Path::new(self.destination.trim()).join("UserData")
        } else {
            PathBuf::from(self.data_directory.trim())
        }
    }

    fn custom_data_directory(&self) -> Option<PathBuf> {
        if self.instance_layout == config::InstanceLayoutMode::Vanilla
            || self.portable_mode
            || self.data_directory.trim() == system_data_directory()
        {
            None
        } else {
            Some(PathBuf::from(self.data_directory.trim()))
        }
    }

    fn data_directory_error(&self) -> Option<String> {
        self.custom_data_directory().and_then(|path| {
            platform::validate_data_directory_in(
                &path,
                Path::new(self.destination.trim()),
                self.language,
            )
            .err()
            .map(|error| error.to_string())
        })
    }

    fn entry_point_label(&self) -> &'static str {
        match self.entry_point {
            config::EntryPoint::Classic => i18n::text(self.language, "ui.classic"),
            config::EntryPoint::Neo => i18n::text(self.language, "ui.neo"),
            config::EntryPoint::Both => i18n::text(self.language, "ui.both"),
        }
    }

    fn install_method_label(&self) -> &'static str {
        match self.install_method {
            InstallMethod::Mmc => i18n::text(self.language, "mode.mmc"),
            InstallMethod::Vanilla => i18n::text(self.language, "mode.vanilla"),
            InstallMethod::Custom => i18n::text(self.language, "mode.custom"),
            InstallMethod::ExtractOnly => i18n::text(self.language, "mode.extract"),
        }
    }

    fn start_install(&mut self, destination: PathBuf, setup: LauncherSetup) {
        if self.installing {
            return;
        }
        let (sender, receiver) = mpsc::channel();
        let source = self.source.clone();
        let entry_point = self.entry_point;
        let desktop_shortcuts = self.desktop_shortcuts && !self.portable_mode;
        let start_menu_shortcuts = self.start_menu_shortcuts && !self.portable_mode;
        let launch_monitor = self.launch_monitor;
        let launch_after = self.launch_after && entry_point != config::EntryPoint::Both;
        self.install_receiver = Some(receiver);
        self.completed_files = None;
        self.installing = true;
        self.extracting_only = false;
        self.install_progress = 0.0;
        self.install_log.clear();
        self.status.clear();
        std::thread::spawn(move || {
            let result = {
                let mut report = |fraction: f32, text: &str| {
                    let _ = sender.send(InstallMessage::Progress {
                        fraction,
                        text: text.to_owned(),
                    });
                };
                install_with_progress(
                    &source,
                    &destination,
                    entry_point,
                    desktop_shortcuts,
                    start_menu_shortcuts,
                    setup,
                    launch_after,
                    launch_monitor,
                    &mut report,
                )
                .map_err(|error| format!("{error:#}"))
            };
            let _ = sender.send(InstallMessage::Finished(result));
        });
    }

    fn start_extract_only(&mut self, destination: PathBuf) {
        if self.installing {
            return;
        }
        let (sender, receiver) = mpsc::channel();
        let source = self.source.clone();
        let entry_point = self.entry_point;
        let desktop_shortcuts = self.desktop_shortcuts && !self.portable_mode;
        let start_menu_shortcuts = self.start_menu_shortcuts && !self.portable_mode;
        let portable_mode = self.portable_mode;
        self.screen = InstallerScreen::Extracting;
        self.install_receiver = Some(receiver);
        self.completed_files = None;
        self.installing = true;
        self.extracting_only = true;
        self.install_progress = 0.0;
        self.install_log.clear();
        self.status.clear();
        std::thread::spawn(move || {
            let result = {
                let mut report = |fraction: f32, text: &str| {
                    let _ = sender.send(InstallMessage::Progress {
                        fraction,
                        text: text.to_owned(),
                    });
                };
                extract_only_with_progress(
                    &source,
                    &destination,
                    entry_point,
                    desktop_shortcuts,
                    start_menu_shortcuts,
                    portable_mode,
                    &mut report,
                )
                .map_err(|error| format!("{error:#}"))
            };
            let _ = sender.send(InstallMessage::Finished(result));
        });
    }

    fn apply_instance_layout_defaults(&mut self) {
        match self.instance_layout {
            config::InstanceLayoutMode::Mmc => {
                self.portable_mode = false;
                self.register_instance_store = false;
                self.instance_store_format = config::InstanceStoreFormat::Prism;
                // MMC/Prism mode only selects how launcher data is managed. It
                // must not make the launcher binaries inherit the shell's
                // directory (or a Prism instance directory). Keep the
                // install tree at the platform installer location, just as
                // the original NSIS package did.
                self.destination = default_install_dir();
                self.extract_destination = format!("{}-extracted", self.destination);
            }
            config::InstanceLayoutMode::Vanilla => {
                self.portable_mode = true;
                self.register_instance_store = true;
                self.instance_store_format = config::InstanceStoreFormat::VanillaCompatible;
                if let Some(install_directory) = vanilla_install_directory() {
                    self.destination = install_directory.display().to_string();
                    self.extract_destination = format!("{}-extracted", self.destination);
                }
                self.instance_store_path = Path::new(&self.destination)
                    .parent()
                    .map(|path| path.display().to_string())
                    .unwrap_or_else(|| self.destination.clone());
                let detected: Vec<_> = luna_installer_shell::migration::candidates(Path::new(
                    &self.instance_store_path,
                ))
                .into_iter()
                .filter(|p| p.join("versions").is_dir())
                .collect();
                if detected.len() == 1 {
                    self.instance_store_path = detected[0].display().to_string();
                }
                self.migration = None;
                self.migration_confirmed = false;
            }
            config::InstanceLayoutMode::Custom => {}
        }
    }

    fn launcher_setup(&self, _destination: &Path) -> LauncherSetup {
        match self.instance_layout {
            config::InstanceLayoutMode::Mmc => LauncherSetup {
                migration: None,
                instance_layout: config::InstanceLayoutMode::Mmc,
                portable_mode: false,
                add_to_path: self.add_to_path,
                data_dir: self.custom_data_directory(),
                register_instance_store: self.register_instance_store,
                instance_store_path: if self.register_instance_store {
                    Some(PathBuf::from(self.instance_store_path.trim()))
                } else {
                    None
                },
                instance_store_format: self.instance_store_format,
            },
            config::InstanceLayoutMode::Vanilla => LauncherSetup {
                migration: self.migration.clone(),
                instance_layout: config::InstanceLayoutMode::Vanilla,
                portable_mode: true,
                add_to_path: false,
                data_dir: None,
                register_instance_store: true,
                instance_store_path: Some(PathBuf::from(self.instance_store_path.trim())),
                instance_store_format: config::InstanceStoreFormat::VanillaCompatible,
            },
            config::InstanceLayoutMode::Custom => LauncherSetup {
                migration: None,
                instance_layout: config::InstanceLayoutMode::Custom,
                portable_mode: self.portable_mode,
                add_to_path: self.add_to_path && !self.portable_mode,
                data_dir: self.custom_data_directory(),
                register_instance_store: self.register_instance_store,
                instance_store_path: if self.register_instance_store {
                    Some(PathBuf::from(self.instance_store_path.trim()))
                } else {
                    None
                },
                instance_store_format: self.instance_store_format,
            },
        }
    }
    fn path_field(&mut self, ui: &mut Ui, field: Field, key: &str) {
        let lang = self.language;
        let path = match field {
            Field::Program => &mut self.destination,
            Field::Store => &mut self.instance_store_path,
            Field::Data => &mut self.data_directory,
            Field::Archive => &mut self.extract_destination,
            #[cfg(windows)]
            Field::Update => unreachable!(),
        };
        ui.text(i18n::text(lang, key));
        ui.row().w_fill().gap(8).children(|ui| {
            ui.text_input(path).w_fill();
            if ui.button(i18n::text(lang, "browse")).outline().clicked() {
                self.picker = Some((field, folder::FolderPicker::new(path, lang)));
            }
        });
    }
    #[cfg(windows)]
    fn update(&mut self, ui: &mut Ui, path: PathBuf) {
        let source = self.source.clone();
        let launch = self.launch_after;
        self.status.clear();
        self.maintenance = Some(Maintenance::Checking(std::thread::spawn(move || {
            let target = crate::upgrade_prompt::validate_installation(&path)?;
            crate::upgrade_prompt::check(&source, &target, false, launch, None)?
                .context("missing package version")
        })));
        ui.request_repaint();
    }
    #[cfg(windows)]
    fn draw_maintenance(&mut self, ui: &mut Ui) {
        match self.maintenance.as_mut().unwrap() {
            Maintenance::Checking(task) if !task.is_finished() => {
                ui.column().fill().p(26).gap(16).children(|ui| {
                    header(ui, &mut self.language);
                    ui.heading(i18n::text(self.language, "update.checking"));
                });
                ui.request_repaint_after(Duration::from_millis(60));
            }
            Maintenance::Checking(_) => {
                let Some(Maintenance::Checking(task)) = self.maintenance.take() else {
                    unreachable!()
                };
                match task
                    .join()
                    .unwrap_or_else(|_| Err(anyhow::anyhow!("version check interrupted")))
                {
                    Ok(offer) => {
                        self.maintenance = Some(Maintenance::Update(Box::new(
                            update_window::Confirmation::new(offer, self.language, true),
                        )))
                    }
                    Err(error) => self.status = format!("{error:#}"),
                }
                ui.request_repaint();
            }
            Maintenance::Update(page) => {
                page.ui(ui);
                if let Some(language) = page.cancelled() {
                    self.language = language;
                    self.maintenance = None;
                    ui.request_repaint();
                }
            }
            Maintenance::Uninstall(page) => {
                page.ui(ui);
                if let Some(language) = page.cancelled() {
                    self.language = language;
                    self.maintenance = None;
                    ui.request_repaint();
                }
            }
        }
    }
    fn home(&mut self, ui: &mut Ui) {
        let lang = self.language;
        ui.heading(i18n::text(lang, "home.title"));
        #[cfg(windows)]
        if self
            .entries
            .iter()
            .any(|entry| entry == luna_installer_shell::version::PACKAGE_ENTRY)
        {
            let mut selected = None;
            let mut uninstall = None;
            ui.text(i18n::text(lang, "home.select")).muted();
            for install in self.update_installations.iter().flatten() {
                let mode = match install.layout {
                    Some(Layout::Mmc) => "MMC / Prism",
                    Some(Layout::Vanilla) => "PCL / HMCL",
                    Some(Layout::Custom) => i18n::text(self.language, "mode.custom"),
                    None => "LunaLauncher",
                };
                ui.card().w_fill().p(16).gap(8).children(|ui| {
                    ui.row().w_fill().gap(12).children(|ui| {
                        ui.heading(mode);
                        if install.portable {
                            ui.badge(i18n::text(lang, "home.portable"));
                        }
                    });
                    ui.text(display_path(&install.path))
                        .w_fill()
                        .muted()
                        .selectable();
                    ui.row().w_fill().gap(8).children(|ui| {
                        if ui
                            .button(i18n::text(lang, "home.update"))
                            .outline()
                            .clicked()
                        {
                            selected = Some(install.path.clone());
                        }
                        if ui
                            .button(i18n::text(lang, "uninstall.start"))
                            .ghost()
                            .clicked()
                        {
                            uninstall = Some(install.path.clone());
                        }
                    });
                });
            }
            if let Some(path) = uninstall {
                match crate::uninstall::relocate(&path, false, false) {
                    Ok(true) => ui.quit(),
                    Ok(false) => {
                        self.maintenance = Some(Maintenance::Uninstall(
                            uninstall_window::UninstallWindow::new(path, lang, false, true),
                        ));
                        ui.request_repaint();
                    }
                    Err(error) => self.status = error.to_string(),
                }
                return;
            }
            if let Some(path) = selected {
                self.update(ui, path);
            }
            if ui.button(i18n::text(lang, "home.browse")).ghost().clicked() {
                self.picker = Some((
                    Field::Update,
                    folder::FolderPicker::new(&self.destination, lang),
                ));
            }
        }
        ui.separator();
        ui.text(i18n::text(lang, "home.new_hint")).muted();
        if ui
            .button(i18n::text(lang, "home.new"))
            .primary()
            .large()
            .clicked()
        {
            self.screen = WizardUi;
            self.status.clear();
        }
    }
    fn choose_ui(&mut self, ui: &mut Ui) {
        let t = |k| i18n::text(self.language, k);
        ui.heading(t("wizard.ui_title"));
        ui.text(t("wizard.ui_help")).muted();
        let has_neo = self
            .entries
            .iter()
            .any(|p| p.eq_ignore_ascii_case("luna-neo-ui.exe") || p == "luna-neo-ui");
        ui.row().w_fill().gap(12).children(|ui| {
            for (index, entry, key) in [
                (0, EntryPoint::Classic, "ui.classic"),
                (1, EntryPoint::Neo, "ui.neo"),
            ] {
                ui.card()
                    .w_fill()
                    .p(12)
                    .gap(10)
                    .disabled(index == 1 && !has_neo)
                    .children(|ui| {
                        ui.image(&self.previews[index]).size(238, 142);
                        ui.radio(&mut self.entry_point, entry, t(key));
                    });
            }
        });
        ui.radio(&mut self.entry_point, EntryPoint::Both, t("ui.both"))
            .disabled(!has_neo);
    }
    fn method(&mut self, ui: &mut Ui) {
        let t = |k| i18n::text(self.language, k);
        ui.heading(t("wizard.method_title"));
        let previous = self.install_method;
        for (method, key) in [
            (InstallMethod::Mmc, "mode.mmc"),
            (InstallMethod::Vanilla, "mode.vanilla"),
            (InstallMethod::Custom, "mode.custom"),
            (InstallMethod::ExtractOnly, "mode.extract"),
        ] {
            ui.card().w_fill().p(12).gap(6).children(|ui| {
                ui.radio(&mut self.install_method, method, t(key));
                ui.text(i18n::text(self.language, &format!("{key}.help")))
                    .muted();
            });
        }
        if previous != self.install_method {
            self.instance_layout = match self.install_method {
                InstallMethod::Mmc | InstallMethod::ExtractOnly => Layout::Mmc,
                InstallMethod::Vanilla => Layout::Vanilla,
                InstallMethod::Custom => Layout::Custom,
            };
            self.migration = None;
            self.migration_confirmed = false;
            self.apply_instance_layout_defaults();
            if self.install_method == InstallMethod::ExtractOnly {
                self.destination = format!("{}-extracted", default_install_dir());
            }
        }
    }
    fn data(&mut self, ui: &mut Ui) {
        let lang = self.language;
        let t = |k| i18n::text(lang, k);
        ui.heading(t("wizard.data_title"));
        if self.instance_layout == Layout::Custom {
            ui.checkbox(&mut self.portable_mode, t("portable"));
        }
        if !self.portable_mode {
            self.path_field(ui, Field::Data, "data.path");
            ui.text(t("data.path_help")).muted();
            if ui.button(t("data.reset")).ghost().clicked() {
                self.data_directory = system_data_directory();
            }
        } else {
            ui.text(format!(
                "{} {}",
                t("data.portable_path"),
                self.effective_data_directory().display()
            ));
        }
        if self.instance_layout != Layout::Vanilla {
            ui.checkbox(&mut self.register_instance_store, t("data.extra_store"));
        }
        if self.register_instance_store {
            self.path_field(ui, Field::Store, "custom.instance");
            if self.instance_layout != Layout::Vanilla {
                ui.radio(
                    &mut self.instance_store_format,
                    config::InstanceStoreFormat::Prism,
                    t("mode.mmc"),
                );
                ui.radio(
                    &mut self.instance_store_format,
                    config::InstanceStoreFormat::VanillaCompatible,
                    t("mode.vanilla"),
                );
            } else {
                for path in luna_installer_shell::migration::candidates(
                    Path::new(&self.destination)
                        .parent()
                        .unwrap_or(Path::new(&self.instance_store_path)),
                ) {
                    if ui.button(path.display()).outline().clicked() {
                        self.instance_store_path = path.display().to_string();
                    }
                }
            }
        }
    }
    fn review(&mut self, ui: &mut Ui) -> bool {
        let lang = self.language;
        let t = |key| i18n::text(lang, key);
        ui.heading(t("wizard.review_title"));
        ui.card().w_fill().p(16).gap(10).children(|ui| {
            ui.text(format!(
                "{}   ·   {}",
                self.entry_point_label(),
                self.install_method_label()
            ));
            ui.text(format!("{} {}", t("install.directory"), self.destination));
            if self.install_method != InstallMethod::ExtractOnly {
                ui.text(format!(
                    "{} {}",
                    t("data.path"),
                    self.effective_data_directory().display()
                ));
            }
            if self.register_instance_store {
                ui.text(format!(
                    "{} {}",
                    t("custom.instance"),
                    self.instance_store_path
                ));
            }
            if !self.portable_mode {
                for (enabled, key) in [
                    (self.desktop_shortcuts, "shortcuts.desktop"),
                    (self.start_menu_shortcuts, "shortcuts.start"),
                    (
                        self.add_to_path && self.supports_user_path(),
                        "shortcuts.path",
                    ),
                ] {
                    if enabled {
                        ui.text(t(key)).muted();
                    }
                }
            }
        });
        if self.instance_layout != Layout::Vanilla {
            return true;
        }
        if self.migration_source != self.instance_store_path || self.migration.is_none() {
            self.migration = Some(luna_installer_shell::migration::scan_from(
                Path::new(self.instance_store_path.trim()),
                Path::new(&self.destination)
                    .parent()
                    .unwrap_or(Path::new(&self.destination)),
            ));
            self.migration_source = self.instance_store_path.clone();
            self.migration_confirmed = false;
        }
        ui.heading(i18n::text(lang, "migration.title"));
        ui.text(i18n::text(lang, "migration.hint")).muted();
        let plan = self.migration.as_mut().unwrap();
        ui.text(plan.root.display());
        for profile in &mut plan.profiles {
            ui.text(format!("{} · {}", profile.name, profile.evidence));
            let old = profile.mode.clone();
            ui.row().gap(16).children(|ui| {
                ui.radio(
                    &mut profile.mode,
                    "isolated".into(),
                    i18n::text(lang, "migration.isolated"),
                );
                ui.radio(
                    &mut profile.mode,
                    "shared".into(),
                    i18n::text(lang, "migration.shared"),
                );
            });
            if old != profile.mode {
                self.migration_confirmed = false;
            }
            if profile.mode != "auto" {
                ui.text(if profile.mode == "shared" {
                    plan.root.display()
                } else {
                    profile.path.display()
                })
                .muted();
            }
        }
        for warning in &plan.warnings {
            ui.alert(warning);
        }
        ui.checkbox(
            &mut self.migration_confirmed,
            i18n::text(lang, "migration.confirm"),
        );
        if ui
            .button(i18n::text(lang, "migration.scan"))
            .outline()
            .clicked()
        {
            self.migration = None;
            self.migration_confirmed = false;
            return false;
        }
        self.migration_confirmed && plan.profiles.iter().all(|p| p.mode != "auto")
    }
    fn archive_page(&mut self, ui: &mut Ui) {
        let lang = self.language;
        let t = |key| i18n::text(lang, key);
        ui.heading(t("archive.title"));
        ui.text_input(&mut self.search)
            .w_fill()
            .placeholder(t("archive.filter"));
        let filter = self.search.to_lowercase();
        ui.scroll().h(190).w_fill().children(|ui| {
            ui.column().gap(5).children(|ui| {
                for name in &self.entries {
                    if name.to_lowercase().contains(&filter) {
                        ui.text(name).selectable();
                    }
                }
            });
        });
        self.path_field(ui, Field::Archive, "archive.destination");
        if ui.button(t("footer.open_archive")).outline().clicked()
            && let Err(e) = platform::open_with_archive_manager(&self.source.path)
        {
            self.status = e.to_string();
        }
        if ui
            .button(t("archive.extract_all"))
            .primary()
            .disabled(self.extract_destination.trim().is_empty())
            .clicked()
        {
            let dest = PathBuf::from(self.extract_destination.trim());
            let src = self.source.clone();
            let (tx, rx) = mpsc::channel();
            self.install_receiver = Some(rx);
            self.completed_files = None;
            self.installing = true;
            self.extracting_only = true;
            self.screen = Extracting;
            self.install_progress = 0.;
            self.install_log.clear();
            self.status.clear();
            std::thread::spawn(move || {
                let result = archive::extract_with_progress(&src, &dest, &mut |n, total| {
                    let _ = tx.send(InstallMessage::Progress {
                        fraction: n as f32 / total.max(1) as f32,
                        text: format!("{n} / {total}"),
                    });
                })
                .map_err(|e| format!("{e:#}"));
                let _ = tx.send(InstallMessage::Finished(result));
            });
        }
    }
    fn progress(&mut self, ui: &mut Ui) {
        let lang = self.language;
        let done = !self.installing;
        ui.heading(if !done {
            if self.extracting_only {
                i18n::text(lang, "progress.extract")
            } else {
                i18n::text(lang, "progress.install")
            }
        } else if self.completed_files.is_some() {
            i18n::text(lang, "progress.done")
        } else {
            i18n::text(lang, "progress.failed")
        });
        ui.text(format!("{:.0}%", self.install_progress * 100.));
        ui.progress(self.install_progress as f64).w_fill();
        if let Some(count) = self.completed_files {
            ui.text(
                i18n::text(
                    lang,
                    if self.extracting_only {
                        "progress.extracted"
                    } else {
                        "progress.installed"
                    },
                )
                .replace("{count}", &count.to_string()),
            );
        } else if done {
            ui.alert(&self.status);
        }
        ui.checkbox(
            &mut self.details,
            i18n::text(self.language, "progress.details"),
        );
        if self.details {
            ui.text(&self.install_log).selectable();
        }
    }
    fn page(&mut self, ui: &mut Ui) -> bool {
        let lang = self.language;
        let t = |k| i18n::text(lang, k);
        let mut ready = true;
        match self.screen {
            Home => self.home(ui),
            WizardUi => self.choose_ui(ui),
            WizardMethod => self.method(ui),
            WizardLocation => {
                ui.heading(t("wizard.location_title"));
                self.path_field(ui, Field::Program, "install.directory");
                if self.install_method == InstallMethod::ExtractOnly {
                    ui.checkbox(&mut self.portable_mode, t("portable"));
                    ui.text(t("extract.options")).muted();
                }
            }
            WizardData => self.data(ui),
            WizardShortcuts => {
                ui.heading(t("wizard.shortcuts_title"));
                ui.checkbox(&mut self.desktop_shortcuts, t("shortcuts.desktop"));
                ui.checkbox(&mut self.start_menu_shortcuts, t("shortcuts.start"));
                if cfg!(windows) && self.supports_user_path() {
                    ui.checkbox(&mut self.add_to_path, t("shortcuts.path"));
                }
                ui.text(t("wizard.shortcuts_help")).muted();
            }
            WizardReview => ready = self.review(ui),
            ArchiveViewer => self.archive_page(ui),
            Extracting => self.progress(ui),
            LaunchChoice => launch_choices(
                ui,
                Path::new(&self.destination),
                self.launch_monitor,
                lang,
                &mut self.status,
                None,
            ),
        }
        if matches!(self.screen, WizardLocation | WizardReview) {
            if let Err(e) =
                crate::app::validate_new_installation_in(Path::new(self.destination.trim()), lang)
            {
                ui.alert(e);
                ready = false;
            }
        }
        if matches!(self.screen, WizardData | WizardReview)
            && self.install_method != InstallMethod::ExtractOnly
        {
            if let Some(error) = self.data_directory_error() {
                ui.alert(error);
                ready = false;
            }
            if self.register_instance_store && self.instance_store_path.trim().is_empty() {
                ui.alert(i18n::text(lang, "data.required"));
                ready = false;
            }
        }
        if let Some(error) = &self.entries_error {
            ui.alert(format!("{} {error}", t("archive.error")));
            ready = false;
        }
        if !self.status.is_empty() && !matches!(self.screen, Extracting | LaunchChoice) {
            ui.alert(&self.status);
        }
        ready
    }
    fn navigation(&mut self, ui: &mut Ui, ready: bool) {
        let lang = self.language;
        let t = |k| i18n::text(lang, k);
        let mut pages = vec![Home, WizardUi, WizardMethod, WizardLocation];
        if self.install_method != InstallMethod::ExtractOnly {
            pages.push(WizardData);
        }
        if !self.portable_mode {
            pages.push(WizardShortcuts);
        }
        pages.push(WizardReview);
        let index = pages.iter().position(|p| *p == self.screen);
        ui.row().w_fill().gap(10).children(|ui| {
            if self.screen == Home {
                if ui.button(t("footer.view")).ghost().clicked() {
                    self.screen = ArchiveViewer;
                    self.status.clear();
                }
                ui.spacer();
            } else if !matches!(self.screen, Extracting | LaunchChoice) {
                if ui.button(t("wizard.back")).outline().clicked() {
                    self.screen = index.map(|i| pages[i - 1]).unwrap_or(Home);
                    self.status.clear();
                    self.migration = None;
                    return;
                }
                if let Some(i) = index {
                    ui.text(format!("{i} / {}", pages.len() - 1)).muted();
                }
                ui.spacer();
                if self.screen == WizardReview {
                    let label = if self.install_method == InstallMethod::ExtractOnly {
                        t("extract.button")
                    } else {
                        t("install.button")
                    };
                    if ui.button(label).primary().disabled(!ready).clicked() {
                        self.launch_monitor = platform::current_cursor_monitor();
                        let dir = PathBuf::from(self.destination.trim());
                        self.screen = Extracting;
                        if self.install_method == InstallMethod::ExtractOnly {
                            self.start_extract_only(dir);
                        } else {
                            let setup = self.launcher_setup(&dir);
                            self.start_install(dir, setup);
                        }
                        ui.request_repaint();
                    }
                } else if let Some(i) = index
                    && ui
                        .button(t("wizard.next"))
                        .primary()
                        .disabled(!ready)
                        .clicked()
                {
                    self.screen = pages[i + 1];
                }
                return;
            }
            if !self.installing
                && ui
                    .button(i18n::text(lang, "common.close"))
                    .outline()
                    .clicked()
            {
                ui.quit();
            }
        });
    }
}
fn display_path(path: &Path) -> String {
    let dir = path.to_string_lossy();
    if let Some(unc) = dir.strip_prefix(r"\\?\UNC\") {
        format!(r"\\{unc}")
    } else {
        dir.strip_prefix(r"\\?\").unwrap_or(&dir).to_owned()
    }
}
impl App for InstallerApp {
    fn close_requested(&mut self, window: cpui::Window) -> bool {
        #[cfg(windows)]
        match &mut self.maintenance {
            Some(Maintenance::Update(page)) => return page.close_requested(window),
            Some(Maintenance::Uninstall(page)) => return page.close_requested(window),
            _ => (),
        }
        #[cfg(windows)]
        if let Some(page) = self.chooser.as_mut() { return page.close_requested(window); }
        !self.installing
    }
    fn ui(&mut self, ui: &mut Ui) {
        #[cfg(windows)]
        if self.maintenance.is_some() {
            self.draw_maintenance(ui);
            return;
        }
        self.poll_install(ui);
        #[cfg(windows)]
        if self.screen == LaunchChoice {
            self.chooser.get_or_insert_with(|| Chooser {
                upkeep: Default::default(), dir: PathBuf::from(&self.destination), monitor: self.launch_monitor,
                data: None, language: self.language, status: String::new(),
            }).ui(ui);
            return;
        }
        if let Some((field, picker)) = &mut self.picker {
            if let Some(result) = picker.draw(ui) {
                let field = *field;
                self.picker = None;
                if let Some(path) = result {
                    let value = display_path(&path);
                    match field {
                        Field::Data => self.data_directory = value,
                        Field::Store => self.instance_store_path = value,
                        Field::Program => self.destination = value,
                        Field::Archive => self.extract_destination = value,
                        #[cfg(windows)]
                        Field::Update => self.update(ui, path),
                    }
                }
            }
            return;
        }
        ui.column().fill().p(26).gap(16).children(|ui| {
            header(ui, &mut self.language);
            let mut ready = false;
            ui.scroll().fill().children(|ui| {
                ui.column().w_fill().gap(14).children(|ui| {
                    ready = self.page(ui);
                });
            });
            ui.separator();
            self.navigation(ui, ready);
        });
    }
}

#[cfg(test)]
#[test]
fn render_setup_locales() {
    let root = tempfile::tempdir().unwrap();
    let zip = root.path().join("setup.zip");
    let mut writer = zip::ZipWriter::new(std::fs::File::create(&zip).unwrap());
    for name in [
        luna_installer_shell::version::PACKAGE_ENTRY,
        "luna-neo-ui.exe",
        "lunalauncher.exe",
    ] {
        writer
            .start_file(name, zip::write::SimpleFileOptions::default())
            .unwrap();
    }
    writer.finish().unwrap();
    let mut app = InstallerApp::new(
        PayloadSource::from_path(zip).unwrap(),
        false,
        Some(root.path().join("Luna")),
    );
    #[cfg(windows)]
    {
        app.update_installations = Some(vec![crate::upgrade_prompt::Installation {
            path: PathBuf::from(r"D:\Games\LunaLauncher"),
            layout: Some(Layout::Vanilla),
            portable: true,
        }]);
    }
    for (language, theme, scale) in [
        (Language::English, Theme::dark(), 1.0),
        (Language::SimplifiedChinese, Theme::light(), 1.5),
        (Language::English, Theme::light(), 2.0),
    ] {
        app.language = language;
        let mut target = cpui::Offscreen::new(760., 620., scale).unwrap();
        let mut ctx = cpui::Context::new(theme);
        for screen in [
            Home,
            WizardUi,
            WizardMethod,
            WizardLocation,
            WizardData,
            WizardShortcuts,
            WizardReview,
            ArchiveViewer,
            Extracting,
            LaunchChoice,
        ] {
            app.screen = screen;
            ctx.frame(&mut target, &mut app);
            let image = target.snapshot();
            assert!(image.pixels.iter().any(|p| *p != image.pixels[0]));
            if let Some(dir) = std::env::var_os("LUNA_SETUP_SNAPSHOTS") {
                let path = PathBuf::from(dir).join(format!(
                    "{}-{}-{screen:?}.raw",
                    language.code(),
                    image.width
                ));
                std::fs::write(
                    path,
                    image
                        .pixels
                        .iter()
                        .flat_map(|p| p.to_le_bytes())
                        .collect::<Vec<_>>(),
                )
                .unwrap();
            }
        }
    }
}

#[cfg(test)]
#[test]
fn chooser_fills_window_at_each_scale() {
    let mut chooser = Chooser {
        #[cfg(windows)]
        upkeep: Default::default(),
        dir: PathBuf::from(r"C:\Users\Example\AppData\Local\Programs\LunaLauncher"),
        data: None,
        monitor: None,
        language: Language::SimplifiedChinese,
        status: String::new(),
    };
    for (width, height, scale) in [(460., 320., 1.), (640., 480., 1.), (540., 360., 1.5), (760., 620., 2.)] {
        let mut surface = cpui::Offscreen::new(width, height, scale).unwrap();
        let mut context = cpui::Context::new(Theme::dark());
        context.frame(&mut surface, &mut chooser);
        let snapshot = surface.snapshot();
        let stride = snapshot.width as usize;
        let rows = snapshot.pixels.chunks_exact(stride);
        for band in [
            rows.clone().take(rows.len() / 5).collect::<Vec<_>>(),
            rows.clone().rev().take(rows.len() / 5).collect(),
        ] {
            assert!(
                band.iter()
                    .any(|r| r[stride * 4 / 5..].iter().any(|p| *p != snapshot.pixels[0]))
            );
        }
        if let Some(dir) = std::env::var_os("LUNA_SETUP_SNAPSHOTS") {
            let path = PathBuf::from(dir).join(format!("zh-{}-Chooser.raw", snapshot.width));
            std::fs::write(
                path,
                snapshot
                    .pixels
                    .iter()
                    .flat_map(|p| p.to_le_bytes())
                    .collect::<Vec<_>>(),
            )
            .unwrap();
        }
    }
}
