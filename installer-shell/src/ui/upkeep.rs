use super::{update_window::Confirmation, *};
use luna_installer_shell::update::backups::{self, Backup};
use std::thread::{self, JoinHandle};

#[derive(Default)]
pub(super) enum Page {
    #[default]
    Home,
    Repair(String),
    Browse(folder::FolderPicker),
    Check(JoinHandle<Result<crate::upgrade_prompt::Offer>>),
    Confirm(Box<Confirmation>),
    Loading(JoinHandle<Result<Vec<Backup>>>, bool),
    List(Vec<(Backup, bool)>, bool),
    Failed(String),
}
fn total(items: &[(Backup, bool)], selected: bool, lang: Language) -> String {
    let (n, bytes) = items
        .iter()
        .filter(|(_, pick)| !selected || *pick)
        .fold((0, 0u64), |(n, sum), (b, _)| (n + 1, sum + b.bytes));
    i18n::text(lang, "backups.total")
        .replace("{n}", &n.to_string())
        .replace("{size}", &format!("{:.1}", bytes as f64 / 1048576.))
}
impl Page {
    pub(super) fn can_close(&mut self, window: cpui::Window) -> bool {
        match self {
            Self::Loading(_, true) => false,
            Self::Confirm(page) => page.close_requested(window),
            _ => true,
        }
    }
    pub(super) fn actions(&mut self, ui: &mut Ui, dir: &Path, lang: Language) {
        if ui
            .button(i18n::text(lang, "repair.title"))
            .outline()
            .clicked()
        {
            let setup = std::env::current_exe()
                .ok()
                .filter(|p| {
                    p.parent() != Some(dir)
                        && PayloadSource::from_path(p).is_ok_and(|s| s.footer.is_some())
                })
                .or_else(|| {
                    let name = config::load_install(dir).ok()??.adjacent_setup?;
                    if name.file_name().map(Path::new) != Some(name.as_path()) {
                        return None;
                    }
                    let file = dir.parent()?.join(name);
                    file.is_file().then_some(file)
                });
            *self = Self::Repair(setup.as_deref().map(display_path).unwrap_or_default());
            ui.request_repaint();
        }
        if ui
            .button(i18n::text(lang, "backups.title"))
            .outline()
            .clicked()
        {
            let root = dir.to_owned();
            *self = Self::Loading(thread::spawn(move || backups::list(&root)), false);
            ui.request_repaint();
        }
    }
    pub(super) fn draw(&mut self, ui: &mut Ui, dir: &Path, lang: &mut Language) -> bool {
        let mut next = None;
        match self {
            Self::Home => return false,
            Self::Confirm(page) => {
                page.ui(ui);
                if let Some(l) = page.cancelled() {
                    *lang = l;
                    next = Some(Self::Home);
                }
            }
            Self::Browse(picker) => {
                if let Some(result) = picker.draw(ui) {
                    next = Some(Self::Repair(
                        result.as_deref().map(display_path).unwrap_or_default(),
                    ));
                }
            }
            _ => ui.column().fill().p(22).gap(12).children(|ui| {
                header(ui, lang);
                let language = *lang;
                let t = |k| i18n::text(language, k);
                let mut back = true;
                match self {
                    Self::Loading(_, _) | Self::Check(_) => {
                        let deleting = matches!(self, Self::Loading(_, true));
                        back = !deleting;
                        ui.heading(t(if deleting {
                            "backups.deleting"
                        } else if matches!(self, Self::Check(_)) {
                            "update.checking"
                        } else {
                            "folder.loading"
                        }));
                        ui.spacer();
                        let ready = match self {
                            Self::Loading(job, _) => job.is_finished(),
                            Self::Check(job) => job.is_finished(),
                            _ => false,
                        };
                        if ready {
                            let outcome = match std::mem::take(self) {
                                Self::Loading(job, _) => job.join().map(|r| {
                                    r.map(|list| {
                                        Self::List(
                                            list.into_iter().map(|b| (b, false)).collect(),
                                            false,
                                        )
                                    })
                                }),
                                Self::Check(job) => job.join().map(|r| {
                                    r.map(|offer| {
                                        Self::Confirm(Box::new(Confirmation::new(
                                            offer, language, true,
                                        )))
                                    })
                                }),
                                _ => unreachable!(),
                            };
                            next = Some(
                                outcome
                                    .unwrap_or_else(|_| Err(anyhow::anyhow!("Task interrupted")))
                                    .unwrap_or_else(|e| Self::Failed(format!("{e:#}"))),
                            );
                        } else {
                            ui.request_repaint_after(Duration::from_millis(60));
                        }
                    }
                    Self::Repair(path) => {
                        ui.heading(t("repair.title"));
                        ui.text(display_path(dir)).w_fill().muted();
                        ui.text(t("repair.hint")).w_fill();
                        ui.text_input(path).w_fill().placeholder(t("repair.pick"));
                        ui.row().w_fill().gap(8).children(|ui| {
                            if ui.button(t("browse")).outline().clicked() {
                                let start = directories::UserDirs::new()
                                    .and_then(|u| u.download_dir().map(Path::to_owned))
                                    .unwrap_or_else(|| dir.to_path_buf());
                                next = Some(Self::Browse(folder::FolderPicker::setup(
                                    &display_path(&start),
                                    language,
                                )));
                            }
                            if ui.button(t("folder.paste")).outline().clicked()
                                && let Some(text) = ui.clipboard_text()
                            {
                                *path = text.trim().trim_matches('"').into();
                            }
                            ui.spacer();
                            if ui
                                .button(t("repair.check"))
                                .primary()
                                .disabled(path.trim().is_empty())
                                .clicked()
                            {
                                let target = dir.to_owned();
                                let path = PathBuf::from(path.trim().trim_matches('"'));
                                next = Some(Self::Check(thread::spawn(move || {
                                    let source = PayloadSource::from_path(path)?;
                                    anyhow::ensure!(
                                        source.footer.is_some(),
                                        "{}",
                                        i18n::text(language, "repair.invalid")
                                    );
                                    crate::upgrade_prompt::check(
                                        &source, &target, false, true, None,
                                    )?
                                    .context("Missing package version")
                                })));
                            }
                        });
                        ui.spacer();
                    }
                    Self::List(items, confirm) => {
                        ui.heading(t("backups.title"));
                        ui.text(display_path(dir)).w_fill().muted().selectable();
                        if items.is_empty() {
                            ui.text(t("backups.empty"));
                            ui.spacer();
                        } else {
                            if *confirm {
                                ui.text(t("backups.confirm")).w_fill();
                            } else {
                                ui.row().w_fill().gap(8).children(|ui| {
                                    if ui
                                        .button(t("backups.keep"))
                                        .outline()
                                        .disabled(items.len() < 2)
                                        .clicked()
                                    {
                                        for (i, (_, v)) in items.iter_mut().enumerate() {
                                            *v = i != 0;
                                        }
                                    }
                                    if ui.button(t("backups.clear")).ghost().clicked() {
                                        for (_, v) in items.iter_mut() {
                                            *v = false;
                                        }
                                    }
                                    ui.spacer();
                                    ui.text(total(items, false, language)).muted();
                                });
                            }
                            ui.scroll().fill().children(|ui| {
                                ui.column().w_fill().gap(8).children(|ui| {
                                    for (i, (b, pick)) in items.iter_mut().enumerate() {
                                        if *confirm && !*pick {
                                            continue;
                                        }
                                        let label = format!(
                                            "{}{}  ·  {:.1} MiB",
                                            if i == 0 {
                                                format!("{}  ·  ", t("backups.latest"))
                                            } else {
                                                String::new()
                                            },
                                            b.version,
                                            b.bytes as f64 / 1048576.
                                        );
                                        ui.key(&b.path, |ui| {
                                            if *confirm {
                                                ui.text(label);
                                            } else {
                                                ui.checkbox(pick, label);
                                            }
                                            ui.text(
                                                b.path
                                                    .file_name()
                                                    .unwrap_or_default()
                                                    .to_string_lossy(),
                                            )
                                            .muted()
                                            .w_fill();
                                        });
                                    }
                                });
                            });
                            ui.row().w_fill().gap(8).children(|ui| {
                                ui.text(total(items, true, language));
                                ui.spacer();
                                if ui
                                    .button(t(if *confirm {
                                        "backups.yes"
                                    } else {
                                        "backups.delete"
                                    }))
                                    .danger()
                                    .disabled(!items.iter().any(|(_, v)| *v))
                                    .clicked()
                                {
                                    if *confirm {
                                        let root = dir.to_owned();
                                        let selected = items
                                            .iter()
                                            .filter(|(_, v)| *v)
                                            .map(|(b, _)| b.clone())
                                            .collect::<Vec<_>>();
                                        next = Some(Self::Loading(
                                            thread::spawn(move || {
                                                backups::delete(&root, &selected)
                                            }),
                                            true,
                                        ));
                                    } else {
                                        *confirm = true;
                                        ui.request_repaint();
                                    }
                                }
                            });
                        }
                    }
                    Self::Failed(msg) => {
                        ui.scroll().fill().children(|ui| {
                            ui.text(msg.as_str()).w_fill().selectable();
                        });
                    }
                    _ => unreachable!(),
                }
                if back && ui.button(t("folder.back")).outline().clicked() {
                    if let Self::List(_, confirm @ true) = self {
                        *confirm = false;
                        ui.request_repaint();
                    } else {
                        next = Some(Self::Home);
                    }
                }
            }),
        }
        if let Some(page) = next {
            *self = page;
            ui.request_repaint();
        }
        true
    }
}

#[cfg(test)]
#[test]
fn maintenance_preview() {
    let Some(dest) = std::env::var_os("LUNA_SETUP_SNAPSHOTS") else {
        return;
    };
    let Some(dir) = std::env::var_os("LUNA_TEST_BACKUP_READ_ONLY").map(PathBuf::from) else {
        return;
    };
    let items: Vec<_> = backups::list(&dir)
        .unwrap()
        .into_iter()
        .enumerate()
        .map(|(i, b)| (b, i != 0))
        .collect();
    println!("{}", total(&items, false, Language::English));
    for (name, page) in [
        ("backups", Page::List(items.clone(), false)),
        ("confirm", Page::List(items, true)),
        ("repair", Page::Repair(String::new())),
    ] {
        let mut chooser = Chooser {
            dir: PathBuf::from(r"C:\Programs\LunaLauncher"),
            monitor: None,
            data: None,
            language: Language::SimplifiedChinese,
            status: String::new(),
            upkeep: page,
        };
        let mut surface = cpui::Offscreen::new(640., 480., 1.).unwrap();
        let mut ctx = cpui::Context::new(Theme::dark());
        ctx.frame(&mut surface, &mut chooser);
        std::fs::write(
            PathBuf::from(&dest).join(format!("zh-640-{name}.raw")),
            surface
                .snapshot()
                .pixels
                .iter()
                .flat_map(|p| p.to_le_bytes())
                .collect::<Vec<_>>(),
        )
        .unwrap();
    }
}
