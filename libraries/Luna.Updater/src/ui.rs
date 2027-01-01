// SPDX-License-Identifier: MPL-2.0
use crate::Action;
use cpui::{App, Bitmap, Color, Options, Theme, Ui, Window};
use serde_json::Value;
use std::{sync::mpsc, time::Duration};

struct Panel {
    actions: mpsc::Sender<Action>,
    messages: mpsc::Receiver<Value>,
    state: Value,
    paused: bool,
}
impl App for Panel {
    fn close_requested(&mut self, _: Window) -> bool {
        if self.state["stage"] == "install" {
            return false;
        }
        let _ = self.actions.send(Action::Cancel);
        true
    }
    fn ui(&mut self, ui: &mut Ui<'_>) {
        while let Ok(msg) = self.messages.try_recv() {
            if msg["stage"] == "exit" {
                ui.quit();
                return;
            }
            self.state = msg;
        }
        let s = &self.state;
        let zh = s["zh"].as_bool().unwrap_or(false);
        let t = |en: &'static str, cn: &'static str| if zh { cn } else { en };
        let stage = s["stage"].as_str().unwrap_or("");
        ui.column().fill().p(24).gap(14).children(|ui| {
            ui.row().w_fill().gap(10).children(|ui| {
                ui.heading("LunaLauncher");
                ui.spacer();
                ui.text(s["version"].as_str().unwrap_or("")).muted();
            });
            ui.separator();
            ui.heading(match stage {
                "select" => t("Select a version", "选择更新版本"),
                "download" if self.paused => t("Paused", "已暂停"),
                "download" => t("Downloading update", "正在下载更新"),
                "install" => t("Installing update", "正在安装更新"),
                "error" => t("Update failed", "更新失败"),
                "current" => t("Already up to date", "已是最新版本"),
                _ => t("Checking for updates", "正在检查更新"),
            });
            if let Some(versions) = s["versions"].as_array() {
                ui.scroll().fill().children(|ui| {
                    for v in versions {
                        if let Some(tag) = v.as_str() {
                            if ui.button(tag).w_fill().clicked() {
                                let _ = self.actions.send(Action::Select(tag.to_owned()));
                            }
                        }
                    }
                });
            } else if stage == "download" {
                let total = s["total"].as_f64().unwrap_or(1.).max(1.);
                let done = s["done"].as_f64().unwrap_or(0.);
                let speed = s["speed"].as_f64().unwrap_or(0.);
                ui.progress((done / total).clamp(0., 1.)).w_fill();
                ui.row().w_fill().children(|ui| {
                    ui.text(format!(
                        "{:.1} / {:.1} MiB",
                        done / 1048576.,
                        total / 1048576.
                    ));
                    ui.spacer();
                    ui.text(format!("{:.1}%", 100. * done / total));
                });
                if !self.paused {
                    ui.text(format!(
                        "{:.2} MiB/s    ·    {} {}    ·    {}",
                        speed / 1048576.,
                        s["threads"],
                        t("connections", "连接"),
                        if speed > 0. {
                            format!("{} {:.0}s", t("Remaining", "剩余"), (total - done) / speed)
                        } else {
                            String::from("—")
                        }
                    ))
                    .muted();
                }
                ui.spacer();
            } else {
                ui.scroll().fill().children(|ui| {
                    ui.text(s["message"].as_str().unwrap_or(""))
                        .w_fill()
                        .selectable();
                });
            }
            ui.row().w_fill().gap(10).children(|ui| {
                ui.spacer();
                if stage == "download"
                    && ui
                        .button(if self.paused {
                            t("Resume", "继续")
                        } else {
                            t("Pause", "暂停")
                        })
                        .clicked()
                {
                    self.paused = !self.paused;
                    let _ = self.actions.send(Action::Pause(self.paused));
                }
                if stage != "install"
                    && ui
                        .button(if matches!(stage, "error" | "current") {
                            t("Close", "关闭")
                        } else {
                            t("Cancel", "取消")
                        })
                        .clicked()
                {
                    let _ = self.actions.send(Action::Cancel);
                    ui.quit();
                }
            });
        });
        ui.request_repaint_after(Duration::from_millis(100));
    }
}
pub fn run(rx: mpsc::Receiver<Value>, actions: mpsc::Sender<Action>) -> Result<(), cpui::Error> {
    let mut options = Options::new("LunaLauncher")
        .size(500, 340)
        .min_size(440, 320)
        .themes(
            Theme::light().with_accent(Color::hex(0x2463c9)),
            Theme::dark().with_accent(Color::hex(0x93c5fd)),
        );
    if let Ok(icon) = Bitmap::from_png(include_bytes!(
        "../../../launcher/exresources/icons/lunalauncher.png"
    )) {
        options = options.icon(icon);
    }
    cpui::run(
        options,
        Panel {
            actions,
            messages: rx,
            state: Value::Null,
            paused: false,
        },
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use cpui::{
        Context, Offscreen,
        accesskit::{Action as ClickAction, ActionRequest, TreeId},
    };

    #[test]
    fn controls_emit_actions() {
        let (tx, messages) = mpsc::channel();
        let (actions, events) = mpsc::channel();
        let mut app = Panel {
            actions,
            messages,
            state: Value::Null,
            paused: false,
        };
        let mut target = Offscreen::new(440., 320., 1.).unwrap();
        let mut ctx = Context::new(Theme::dark());
        let mut click = |label: &str| {
            ctx.frame(&mut target, &mut app);
            let tree = ctx.accessibility();
            let (id, _) = tree
                .nodes
                .iter()
                .find(|(_, n)| n.label() == Some(label))
                .unwrap();
            assert!(ctx.accessibility_action(ActionRequest {
                action: ClickAction::Click,
                target_tree: TreeId::ROOT,
                target_node: *id,
                data: None
            }));
            ctx.frame(&mut target, &mut app);
        };
        tx.send(serde_json::json!({"stage":"select","versions":["v12","v11"]}))
            .unwrap();
        click("v11");
        tx.send(serde_json::json!({"stage":"download","zh":true,"total":100,"done":52}))
            .unwrap();
        click("暂停");
        click("继续");
        click("取消");
        assert_eq!(
            events.try_iter().collect::<Vec<_>>(),
            [
                Action::Select("v11".into()),
                Action::Pause(true),
                Action::Pause(false),
                Action::Cancel
            ]
        );
    }
}
