use cpui::{App, Ui};
use luna_installer_shell::i18n::{self, Language};
use std::{
    path::PathBuf,
    sync::{
        Arc,
        atomic::{AtomicU8, Ordering},
        mpsc,
    },
    time::Duration,
};

pub(crate) fn run_uninstall(target: PathBuf, purge: bool) -> anyhow::Result<()> {
    let language = Language::detect();
    super::run(
        i18n::text(language, "uninstall.title"),
        UninstallWindow::new(target, language, purge, false),
    )
}

enum Page {
    Confirm,
    ConfirmDeletion,
    Running {
        percent: Arc<AtomicU8>,
        result: mpsc::Receiver<anyhow::Result<()>>,
    },
    Failed(Option<String>),
    Done,
}

pub(super) struct UninstallWindow {
    embedded: bool,
    cancelled: bool,
    target: PathBuf,
    language: Language,
    purge: bool,
    can_purge: bool,
    page: Page,
}

impl UninstallWindow {
    pub(super) fn new(target: PathBuf, language: Language, purge: bool, embedded: bool) -> Self {
        let can_purge = crate::uninstall::can_purge(&target);
        Self {
            target,
            language,
            purge: purge && can_purge,
            can_purge,
            page: Page::Confirm,
            embedded,
            cancelled: false,
        }
    }
    pub(super) fn cancelled(&self) -> Option<Language> {
        self.cancelled.then_some(self.language)
    }

    fn start(&mut self) {
        let target = self.target.clone();
        let purge = self.purge;
        let (tx, result) = mpsc::channel();
        // Coalesce progress updates even when the backend reports every file.
        let percent = Arc::new(AtomicU8::new(0));
        let progress = Arc::clone(&percent);
        self.page = match std::thread::Builder::new().spawn(move || {
            let outcome = crate::uninstall::run(&target, purge, &mut |fraction: f32| {
                if fraction.is_finite() {
                    progress.store((fraction.clamp(0.0, 1.0) * 100.0) as u8, Ordering::Relaxed);
                }
            });
            let _ = tx.send(outcome);
        }) {
            Ok(_) => Page::Running { percent, result },
            Err(error) => Page::Failed(Some(error.to_string())),
        };
    }

    fn poll(&mut self, ui: &mut Ui<'_>) {
        let Page::Running { result, .. } = &self.page else {
            return;
        };
        match result.try_recv() {
            Ok(Ok(())) => self.page = Page::Done,
            Ok(Err(error)) => self.page = Page::Failed(Some(format!("{error:#}"))),
            Err(mpsc::TryRecvError::Disconnected) => self.page = Page::Failed(None),
            Err(mpsc::TryRecvError::Empty) => ui.request_repaint_after(Duration::from_millis(50)),
        }
    }
}

impl App for UninstallWindow {
    fn close_requested(&mut self, _: cpui::Window) -> bool {
        !matches!(self.page, Page::Running { .. })
    }

    fn ui(&mut self, ui: &mut Ui<'_>) {
        self.poll(ui);
        ui.column().fill().p(24).gap(16).children(|ui| {
            super::header(ui, &mut self.language);
            let language = self.language;
            let t = |key: &str| i18n::text(language, key);
            ui.scroll().fill().children(|ui| {
                ui.column()
                    .w_fill()
                    .gap(12)
                    .children(|ui| match &self.page {
                        Page::Confirm => {
                            ui.heading(t("uninstall.confirm"));
                            ui.text(super::display_path(&self.target))
                                .w_fill()
                                .selectable();
                            ui.text(t("uninstall.keep")).w_fill();
                            if self.can_purge {
                                ui.checkbox(&mut self.purge, t("uninstall.purge"));
                            }
                            if self.purge {
                                ui.text(super::display_path(&self.target.join("UserData")))
                                    .w_fill()
                                    .selectable();
                                ui.text(t("uninstall.scope")).w_fill().muted();
                            }
                        }
                        Page::ConfirmDeletion => {
                            ui.heading(t("uninstall.warning"));
                            ui.text(t("uninstall.loss")).w_fill();
                            ui.text(super::display_path(&self.target.join("UserData")))
                                .w_fill()
                                .selectable();
                            ui.text(t("uninstall.scope")).w_fill().muted();
                        }
                        Page::Running { percent, .. } => {
                            ui.heading(t("uninstall.running"));
                            let value = percent.load(Ordering::Relaxed);
                            ui.progress(f64::from(value) / 100.0).w_fill();
                            ui.text(format!("{value}%"));
                            ui.text(super::display_path(&self.target))
                                .w_fill()
                                .selectable();
                        }
                        Page::Failed(error) => {
                            ui.heading(t("uninstall.failed"));
                            ui.text(
                                error
                                    .as_deref()
                                    .unwrap_or_else(|| t("uninstall.interrupted")),
                            )
                            .w_fill()
                            .selectable();
                        }
                        Page::Done => {
                            ui.heading(t("uninstall.done"));
                            ui.progress(1.0).w_fill();
                            ui.text(if self.purge {
                                t("uninstall.scope")
                            } else {
                                t("uninstall.kept")
                            })
                            .w_fill();
                        }
                    });
            });
            ui.separator();
            ui.key(std::mem::discriminant(&self.page), |ui| {
                ui.row().w_fill().justify_end().gap(10).children(|ui| {
                    match self.page {
                        Page::Confirm | Page::Failed(_) => {
                            if ui.button(t("uninstall.cancel")).outline().clicked() {
                                if self.embedded && matches!(self.page, Page::Confirm) {
                                    self.cancelled = true;
                                } else {
                                    ui.quit();
                                }
                                return;
                            }
                            let label = match self.page {
                                Page::Failed(_) => t("uninstall.retry"),
                                _ if self.purge => t("uninstall.next"),
                                _ => t("uninstall.start"),
                            };
                            if ui.button(label).primary().clicked() {
                                // An explicit purge request and each retry still need confirmation.
                                if self.purge {
                                    self.page = Page::ConfirmDeletion;
                                } else {
                                    self.start();
                                }
                                ui.request_repaint();
                            }
                        }
                        Page::ConfirmDeletion => {
                            if ui.button(t("uninstall.back")).outline().clicked() {
                                self.page = Page::Confirm;
                                ui.request_repaint();
                            } else if ui.button(t("uninstall.delete")).danger().clicked() {
                                self.start();
                                ui.request_repaint();
                            }
                        }
                        Page::Done => {
                            if ui.button(t("uninstall.close")).primary().clicked() {
                                ui.quit();
                            }
                        }
                        Page::Running { .. } => {}
                    }
                });
            });
        });
    }
}
