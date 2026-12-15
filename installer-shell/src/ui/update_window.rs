use std::{
    cell::RefCell,
    rc::Rc,
    sync::{
        atomic::{AtomicBool, Ordering},
        mpsc,
    },
    thread::{self, JoinHandle},
    time::Duration,
};

use anyhow::{Context, Result, anyhow};
use cpui::{App, Ui, Window};
use luna_installer_shell::{
    i18n::{self, Language},
    update::{self, LocalUpdate},
};

use super::{header, options};
use crate::{elevation, update_job::UpdateJob};

#[derive(Debug)]
pub(crate) struct UpdateFailureShown;

impl std::fmt::Display for UpdateFailureShown {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("update failed")
    }
}

// winit consumes the process's event loop even if opening the window fails.
// In particular, don't try to open another dialog for a CPUI startup error.
static LOOP_STARTED: AtomicBool = AtomicBool::new(false);

fn run(app: impl App) -> Result<()> {
    anyhow::ensure!(
        !LOOP_STARTED.swap(true, Ordering::Relaxed),
        "update UI already opened"
    );
    let lang = Language::detect();
    let title = i18n::text(lang, "update.title");
    cpui::run(options(title).size(700, 530).min_size(640, 510), app)
        .map_err(|error| anyhow!("update window: {error}"))
}

struct ErrorDialog {
    language: Language,
    message: String,
}

impl App for ErrorDialog {
    fn ui(&mut self, ui: &mut Ui<'_>) {
        ui.column().fill().p(26).gap(16).children(|ui| {
            header(ui, &mut self.language);
            let lang = self.language;
            ui.heading(i18n::text(lang, "update.error"));
            ui.scroll().fill().children(|ui| {
                ui.text(&self.message).w_fill().selectable();
            });
            ui.separator();
            ui.row().w_fill().children(|ui| {
                ui.spacer();
                if ui
                    .button(i18n::text(lang, "common.close"))
                    .large()
                    .primary()
                    .clicked()
                {
                    ui.quit();
                }
            });
        });
    }
}

pub(crate) fn show_error(message: &str) {
    if let Err(error) = run(ErrorDialog {
        language: Language::detect(),
        message: message.into(),
    }) {
        eprintln!("{message}\n{error:#}");
    }
}

pub(super) struct Confirmation {
    embedded: bool,
    cancelled: bool,
    progress: Option<Progress>,
    language: Language,
    target: String,
    versions: String,
    repair: bool,
    start: std::sync::Arc<dyn Fn(Language) -> Result<Option<UpdateJob>> + Send + Sync>,
    pending: Option<JoinHandle<Result<Option<UpdateJob>>>>,
    error: Option<String>,
}

impl App for Confirmation {
    fn close_requested(&mut self, window: Window) -> bool {
        self.pending.is_none()
            && self
                .progress
                .as_mut()
                .is_none_or(|p| p.close_requested(window))
    }

    fn ui(&mut self, ui: &mut Ui<'_>) {
        if let Some(page) = &mut self.progress {
            page.ui(ui);
            return;
        }
        if self.pending.as_ref().is_some_and(JoinHandle::is_finished) {
            match join(self.pending.take().unwrap()) {
                Ok(Some(job)) => {
                    self.progress = Some(Progress::new(job, self.language));
                    ui.request_repaint();
                    return;
                }
                Ok(None) => {
                    ui.quit();
                    return;
                }
                Err(error) => self.error = Some(format!("{error:#}")),
            }
        }
        ui.column().fill().p(26).gap(16).children(|ui| {
            header(ui, &mut self.language);
            let lang = self.language;
            let action = if self.repair {
                i18n::text(lang, "update.repair")
            } else {
                i18n::text(lang, "update.apply")
            };
            ui.scroll().fill().children(|ui| {
                ui.column().w_fill().gap(18).children(|ui| {
                    ui.heading(format!("{action} LunaLauncher")).w_fill();
                    ui.card().w_fill().p(18).gap(10).children(|ui| {
                        ui.heading(&self.versions).w_fill();
                        ui.text(&self.target).w_fill().muted().selectable();
                    });
                    ui.text(i18n::text(lang, "update.exit")).w_fill();
                    ui.text(i18n::text(
                        lang,
                        if self.repair {
                            "update.repair_hint"
                        } else {
                            "update.keep"
                        },
                    ))
                    .w_fill()
                    .muted();
                    if let Some(error) = &self.error {
                        ui.text(error).w_fill().selectable();
                    }
                });
            });
            ui.separator();
            if self.pending.is_some() {
                ui.text(i18n::text(lang, "update.start"));
            } else {
                ui.row().w_fill().gap(10).children(|ui| {
                    ui.spacer();
                    if ui
                        .button(i18n::text(lang, "folder.cancel"))
                        .large()
                        .outline()
                        .clicked()
                    {
                        if self.embedded {
                            self.cancelled = true;
                        } else {
                            ui.quit();
                        }
                        return;
                    }
                    if ui.button(action).large().primary().clicked() {
                        self.error = None;
                        let start = self.start.clone();
                        self.pending = Some(thread::spawn(move || start(lang)));
                    }
                });
            }
        });
        if self.pending.is_some() {
            ui.request_repaint_after(Duration::from_millis(80));
        }
    }
}

impl Confirmation {
    pub(super) fn new(
        offer: crate::upgrade_prompt::Offer,
        language: Language,
        embedded: bool,
    ) -> Self {
        let job = offer.job;
        Self {
            language,
            target: super::display_path(&job.target),
            versions: offer.versions,
            repair: offer.repair,
            start: std::sync::Arc::new(move |lang| {
                crate::upgrade_prompt::prepare_update(job.clone(), lang)
            }),
            pending: None,
            error: None,
            progress: None,
            embedded,
            cancelled: false,
        }
    }
    pub(super) fn cancelled(&self) -> Option<Language> {
        self.cancelled.then_some(self.language)
    }
}

pub(crate) fn confirm_and_start(offer: crate::upgrade_prompt::Offer) -> Result<()> {
    run(Confirmation::new(offer, Language::detect(), false))
}

fn join<T>(handle: JoinHandle<Result<T>>) -> Result<T> {
    handle
        .join()
        .unwrap_or_else(|_| Err(anyhow!("update worker panicked")))
}

fn phase(text: &str, zh: bool) -> String {
    if zh {
        return text.into();
    }
    match text {
        "等待当前安装的启动器退出（最长 120 秒）…" => {
            "Waiting for the launcher to exit (up to 120 seconds)…"
        }
        "正在校验更新内容…" => "Checking the update package…",
        "正在解压更新文件…" => "Extracting files…",
        "正在逐文件替换程序…" => "Replacing program files individually…",
        "正在备份并校验程序文件…" => "Backing up and verifying program files…",
        "正在验证程序并更新系统注册…" => {
            "Verifying files and updating system registration…"
        }
        "更新失败，正在恢复原来的程序…" => {
            "Update failed. Restoring the previous installation…"
        }
        "更新完成，正在重新启动…" => "Update complete. Restarting…",
        "更新完成" => "Update complete",
        other => other,
    }
    .into()
}

enum Completion {
    Applied,
    Declined,
    ExitCode(u32),
}

struct Progress {
    language: Language,
    job: UpdateJob,
    choose: bool,
    chooser: Option<super::Chooser>,
    may_elevate: bool,
    worker: Option<JoinHandle<Result<Completion>>>,
    reports: mpsc::Receiver<(f32, String)>,
    fraction: f32,
    stage: String,
    failure: Option<anyhow::Error>,
    notice: String,
    outcome: Rc<RefCell<Option<Result<()>>>>,
}

impl Progress {
    fn start(&mut self) {
        let job = self.job.clone();

        let (sender, receiver) = mpsc::channel();
        self.reports = receiver;
        self.failure = None;
        self.notice.clear();
        self.stage.clear();
        self.fraction = 0.0;
        self.worker = Some(thread::spawn(move || {
            job.execute(false, &mut |fraction, text| {
                let _ = sender.send((fraction, text.to_owned()));
            })?;
            Ok(Completion::Applied)
        }));
    }

    fn elevate(&mut self) {
        let job = self.job.clone();
        self.notice.clear();
        // CPUI 0.3 does not expose the native window. Capture the foreground
        // window only if it belongs to this process, before starting the thread.
        use windows_sys::Win32::UI::WindowsAndMessaging::{
            GetForegroundWindow, GetWindowThreadProcessId,
        };
        let owner = unsafe {
            let hwnd = GetForegroundWindow();
            let mut pid = 0;
            GetWindowThreadProcessId(hwnd, &mut pid);
            if pid == std::process::id() {
                hwnd as isize
            } else {
                0
            }
        };
        self.worker = Some(thread::spawn(move || {
            let executable = std::env::current_exe()?;
            let mut args = job.worker_args(&executable)?;
            args.push("--elevated-retry".into());
            match elevation::run_and_wait(&executable, &args, owner)? {
                Some(0) => Ok(Completion::Applied),
                Some(code) => Ok(Completion::ExitCode(code)),
                None => Ok(Completion::Declined),
            }
        }));
    }

    fn finish_elevated(&self) -> Result<()> {
        update::refresh_user_integration(&self.job.target)
            .context("files updated; refresh current-user setup integration")?;
        if self.job.launch {
            update::restart_launcher(&self.job.target, self.job.entry, self.job.data.as_deref())?;
        }
        Ok(())
    }

    fn poll(&mut self, ui: &mut Ui<'_>) -> bool {
        let done = self.worker.as_ref().is_some_and(JoinHandle::is_finished);
        if let Some((fraction, stage)) = self.reports.try_iter().last() {
            self.fraction = fraction;
            self.stage = stage;
        }
        if !done {
            return false;
        }
        let lang = self.language;
        // During UAC the original failure is retained so cancellation and
        // launch errors leave the eligible retry actions available.
        match join(self.worker.take().unwrap()) {
            Ok(Completion::Applied) => {
                if self.failure.take().is_some() {
                    self.may_elevate = false;
                    self.fraction = 1.0;
                    self.stage = "更新完成".into();
                    if let Err(error) = self.finish_elevated() {
                        self.job.record_failure(&error);
                        self.failure = Some(error);
                        return false;
                    }
                }
                *self.outcome.borrow_mut() = Some(Ok(()));
                if self.choose {
                    self.chooser = Some(super::Chooser {
                        upkeep: Default::default(),
                        dir: self.job.target.clone(),
                        language: self.language,
                        status: String::new(),
                        monitor: None,
                        data: self.job.data.clone(),
                    });
                    ui.request_repaint();
                } else {
                    ui.quit();
                }
                return true;
            }
            Ok(Completion::Declined) => self.notice = i18n::text(lang, "update.declined").into(),
            Ok(Completion::ExitCode(code)) => {
                self.notice = format!("{} ({code})", i18n::text(lang, "update.admin_failed"))
            }
            Err(error) if self.failure.is_some() => {
                self.notice = format!(
                    "{}: {error:#}",
                    i18n::text(lang, "update.admin_start_failed")
                )
            }
            Err(error) => self.failure = Some(error),
        }
        false
    }

    fn dismiss(&mut self) {
        if let Some(error) = self.failure.take() {
            *self.outcome.borrow_mut() = Some(Err(error.context(UpdateFailureShown)));
        }
    }
}

impl App for Progress {
    fn close_requested(&mut self, window: Window) -> bool {
        if let Some(page) = &mut self.chooser { return page.close_requested(window); }
        if self.worker.is_some() {
            return false;
        }
        self.dismiss();
        true
    }

    fn ui(&mut self, ui: &mut Ui<'_>) {
        if let Some(page) = &mut self.chooser {
            page.ui(ui);
            return;
        }
        // Only start once CPUI has created the window. A startup failure must
        // not leave a detached worker replacing files as the process exits.
        if self.outcome.borrow().is_some() {
            return;
        }
        if self.worker.is_none() && self.failure.is_none() {
            self.start();
        }
        if self.poll(ui) {
            return;
        }
        ui.column().fill().p(26).gap(16).children(|ui| {
            header(ui, &mut self.language);
            let lang = self.language;
            let waiting = self.worker.is_some() && self.failure.is_some();
            ui.heading(if waiting {
                i18n::text(lang, "update.wait")
            } else if self.failure.is_some() {
                i18n::text(lang, "update.failed")
            } else if matches!(self.job.action, Some(LocalUpdate::Repair(_))) {
                i18n::text(lang, "update.repairing")
            } else {
                i18n::text(lang, "update.running")
            });
            let retry = self.failure.as_ref().is_some_and(update::can_retry_swap);
            let elevate = self.may_elevate
                && self
                    .failure
                    .as_ref()
                    .is_some_and(update::can_retry_as_administrator);
            ui.scroll().fill().children(|ui| {
                ui.column().w_fill().gap(14).children(|ui| {
                    ui.card().w_fill().p(16).gap(12).children(|ui| {
                        ui.text(super::display_path(&self.job.target))
                            .w_fill()
                            .muted()
                            .selectable();
                        let stage = if self.stage.is_empty() {
                            i18n::text(lang, "update.prepare").to_owned()
                        } else {
                            phase(&self.stage, lang == Language::SimplifiedChinese)
                        };
                        ui.text(format!("{:.0}%   {stage}", self.fraction * 100.0))
                            .w_fill();
                        ui.progress(f64::from(self.fraction)).w_fill();
                    });
                    if let Some(error) = &self.failure {
                        if !self.notice.is_empty() {
                            ui.text(&self.notice).w_fill().selectable();
                        }
                        if !waiting && (retry || elevate) {
                            ui.text(i18n::text(
                                lang,
                                if retry {
                                    "update.busy"
                                } else {
                                    "update.retry_hint"
                                },
                            ))
                            .w_fill();
                        }
                        ui.text(format!("{error:#}")).w_fill().selectable();
                    }
                });
            });
            if waiting || self.failure.is_none() {
                return;
            }
            ui.separator();
            ui.row().w_fill().gap(8).children(|ui| {
                ui.spacer();
                if ui
                    .button(i18n::text(lang, "common.close"))
                    .outline()
                    .clicked()
                {
                    self.dismiss();
                    ui.quit();
                } else if retry
                    && ui
                        .button(i18n::text(lang, "update.retry"))
                        .primary()
                        .clicked()
                {
                    self.start();
                } else if elevate
                    && ui
                        .button(i18n::text(lang, "update.admin"))
                        .outline()
                        .clicked()
                {
                    self.elevate();
                }
            });
        });
        if self.worker.is_some() {
            ui.request_repaint_after(Duration::from_millis(80));
        }
    }
}

impl Progress {
    fn new(mut job: UpdateJob, language: Language) -> Self {
        let choose = job.launch
            && job
                .entry
                .or_else(|| update::installed_entry(&job.target).ok())
                == Some(luna_installer_shell::config::EntryPoint::Both);
        if choose {
            job.launch = false;
        }
        Self {
            language,
            job,
            choose,
            chooser: None,
            may_elevate: elevation::is_elevated().is_ok_and(|value| !value),
            worker: None,
            reports: mpsc::channel().1,
            fraction: 0.0,
            stage: String::new(),
            failure: None,
            notice: String::new(),
            outcome: Rc::new(RefCell::new(None)),
        }
    }
}

pub(crate) fn run_update(job: UpdateJob) -> Result<()> {
    let progress = Progress::new(job.prepare()?, Language::detect());
    let outcome = progress.outcome.clone();
    run(progress)?;
    outcome
        .take()
        .unwrap_or_else(|| Err(anyhow!("update did not finish")))
}

#[cfg(test)]
#[test]
fn render_update_locales() {
    use cpui::{Context, Offscreen, Theme};
    use luna_installer_shell::sfx::PayloadSource;
    use std::{fs, path::PathBuf};

    fn capture(
        app: &mut impl App,
        language: Language,
        screen: &str,
        width: f32,
        height: f32,
        scale: f32,
    ) {
        let theme = if language == Language::English {
            Theme::dark()
        } else {
            Theme::light()
        };
        let mut ctx = Context::new(theme);
        let mut target = Offscreen::new(width, height, scale).unwrap();
        ctx.frame(&mut target, app);
        let image = target.snapshot();
        let stride = image.width as usize;
        let rows = image.pixels.len() / stride;
        let bg = image.pixels[0];
        // The language switch should occupy the upper right even on wide windows.
        assert!(
            image
                .pixels
                .chunks_exact(stride)
                .take(rows / 6)
                .any(|row| row[stride * 3 / 4..].iter().any(|&p| p != bg)),
            "{screen}: missing header at right"
        );
        if screen != "UpdateProgress" {
            assert!(
                image
                    .pixels
                    .chunks_exact(stride)
                    .rev()
                    .take(rows / 6)
                    .any(|row| row[stride * 3 / 4..].iter().any(|&p| p != bg)),
                "{screen}: missing footer at right"
            );
        }
        if let Some(dir) = std::env::var_os("LUNA_SETUP_SNAPSHOTS") {
            let dir = PathBuf::from(dir);
            fs::create_dir_all(&dir).unwrap();
            let path = dir.join(format!("{}-{}-{screen}.raw", language.code(), image.width));
            // CPUI snapshots are packed ARGB words. Little-endian bytes are BGRA.
            fs::write(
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

    let path = std::path::Path::new(r"\\?\D:\Games\Minecraft\LunaLauncher");
    let target = super::display_path(path);
    assert_eq!(target, r"D:\Games\Minecraft\LunaLauncher");
    for (language, width, height, scale) in [
        (Language::SimplifiedChinese, 700., 530., 1.),
        (Language::English, 640., 510., 1.),
        (Language::SimplifiedChinese, 960., 680., 1.5),
        (Language::English, 700., 530., 2.),
    ] {
        for repair in [false, true] {
            let mut dialog = Confirmation {
                embedded: false,
                cancelled: false,
                progress: None,
                language,
                target: target.clone(),
                repair,
                versions: if repair {
                    "12.0.0-alpha.2"
                } else {
                    "12.0.0-alpha.1 → 12.0.0-alpha.2"
                }
                .into(),
                start: std::sync::Arc::new(|_| panic!("snapshot must never start an update")),
                pending: None,
                error: None,
            };
            capture(
                &mut dialog,
                language,
                if repair {
                    "RepairConfirm"
                } else {
                    "UpdateConfirm"
                },
                width,
                height,
                scale,
            );
        }
        let mut error = ErrorDialog {
            language,
            message: format!("{target}\n{}", "Access denied.\n".repeat(32)),
        };
        capture(&mut error, language, "UpdateError", width, height, scale);

        // A parked worker keeps the real progress screen active without touching disk.
        let (release, wait) = mpsc::channel::<()>();
        let mut progress = Progress {
            language,
            job: UpdateJob {
                source: PayloadSource {
                    path: PathBuf::new(),
                    footer: None,
                },
                target: path.into(),
                data: None,
                entry: None,
                launch: false,
                action: None,
            },
            choose: false,
            chooser: None,
            may_elevate: true,
            worker: Some(thread::spawn(move || {
                let _ = wait.recv();
                Ok(Completion::Applied)
            })),
            reports: mpsc::channel().1,
            fraction: 0.48,
            stage: "正在解压更新文件…".into(),
            failure: None,
            notice: String::new(),
            outcome: Rc::new(RefCell::new(None)),
        };
        capture(
            &mut progress,
            language,
            "UpdateProgress",
            width,
            height,
            scale,
        );
        drop(release);
        join(progress.worker.take().unwrap()).unwrap();
        progress.failure = Some(std::io::Error::from(std::io::ErrorKind::PermissionDenied).into());
        capture(&mut progress, language, "UpdateRetry", width, height, scale);
    }
}
