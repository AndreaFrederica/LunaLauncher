mod generated {
    include!(concat!(env!("OUT_DIR"), "/installer_i18n.rs"));
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Language {
    SimplifiedChinese,
    English,
    Bundled(&'static str),
}

impl Language {
    pub fn available() -> Vec<Self> {
        let mut languages = vec![Self::SimplifiedChinese, Self::English];
        for locale in generated::BUNDLED_LOCALES {
            if !locale.code.eq_ignore_ascii_case("zh-CN")
                && !locale.code.eq_ignore_ascii_case("en-US")
            {
                languages.push(Self::Bundled(locale.code));
            }
        }
        languages
    }

    pub fn next(self) -> Self {
        let all = Self::available();
        let pos = all.iter().position(|&item| item == self).unwrap_or(0);
        all[(pos + 1) % all.len()]
    }

    fn canonical_code(self) -> &'static str {
        match self {
            Self::SimplifiedChinese => "zh-CN",
            Self::English => "en-US",
            Self::Bundled(code) => code,
        }
    }

    fn from_locale(value: &str) -> Option<Self> {
        let cleaned = value
            .trim()
            .split(['.', ':', '@'])
            .next()?
            .replace('_', "-");
        if cleaned.is_empty() {
            return None;
        }
        for locale in generated::BUNDLED_LOCALES {
            if locale.code.eq_ignore_ascii_case(&cleaned) {
                return Some(if locale.code.eq_ignore_ascii_case("zh-CN") {
                    Self::SimplifiedChinese
                } else if locale.code.eq_ignore_ascii_case("en-US") {
                    Self::English
                } else {
                    Self::Bundled(locale.code)
                });
            }
        }
        let primary = cleaned.split('-').next()?.to_ascii_lowercase();
        if primary == "zh" {
            return Some(Self::SimplifiedChinese);
        }
        if primary == "en" {
            return Some(Self::English);
        }
        for locale in generated::BUNDLED_LOCALES {
            if locale
                .code
                .split('-')
                .next()
                .is_some_and(|code| code.eq_ignore_ascii_case(&primary))
            {
                return Some(Self::Bundled(locale.code));
            }
        }
        None
    }

    pub fn detect() -> Self {
        if let Some(language) = std::env::var("LUNA_SETUP_LANGUAGE")
            .ok()
            .and_then(|s| Self::from_locale(&s))
        {
            return language;
        }

        #[cfg(windows)]
        {
            #[link(name = "kernel32")]
            unsafe extern "system" {
                fn GetUserDefaultLocaleName(lp_locale_name: *mut u16, cch_locale_name: i32) -> i32;
                fn GetUserDefaultUILanguage() -> u16;
            }
            let mut buf = [0u16; 85];
            // SAFETY: buf is a valid writable UTF-16 buffer of length 85 (LOCALE_NAME_MAX_LENGTH).
            let len = unsafe { GetUserDefaultLocaleName(buf.as_mut_ptr(), buf.len() as i32) };
            if len > 1 {
                let name = String::from_utf16_lossy(&buf[..(len as usize - 1)]);
                if let Some(language) = Self::from_locale(&name) {
                    return language;
                }
            }
            // SAFETY: This parameterless query has no caller preconditions.
            let lang_id = unsafe { GetUserDefaultUILanguage() };
            // The low ten bits identify the language across regional variants.
            match lang_id & 0x03ff {
                0x04 => return Self::SimplifiedChinese,
                0x09 => return Self::English,
                _ => {}
            }
        }

        ["LANGUAGE", "LC_ALL", "LANG"]
            .into_iter()
            .filter_map(|key| std::env::var(key).ok())
            .find_map(|value| Self::from_locale(&value))
            .unwrap_or(Self::SimplifiedChinese)
    }

    pub fn code(self) -> &'static str {
        match self {
            Self::SimplifiedChinese => "zh",
            Self::English => "en",
            Self::Bundled(code) => code,
        }
    }

    pub fn name(self) -> &'static str {
        match self.canonical_code() {
            "zh-CN" => "简体中文",
            "zh-TW" => "繁體中文",
            "zh-HK" => "繁體中文（香港）",
            "en-US" => "English",
            "ja-JP" => "日本語",
            "ru-RU" => "Русский",
            "ko-KR" => "한국어",
            "de-DE" => "Deutsch",
            "es-ES" => "Español",
            "fr-FR" => "Français",
            "it-IT" => "Italiano",
            "pl-PL" => "Polski",
            "pt-BR" => "Português (Brasil)",
            "tr-TR" => "Türkçe",
            "uk-UA" => "Українська",
            "vi-VN" => "Tiếng Việt",
            other => other,
        }
    }
}

fn bundled_text(language: Language, key: &str) -> Option<&'static str> {
    let target = language.canonical_code();
    let locale = generated::BUNDLED_LOCALES
        .iter()
        .find(|locale| locale.code.eq_ignore_ascii_case(target))?;
    locale
        .entries
        .binary_search_by_key(&key, |(entry_key, _)| *entry_key)
        .ok()
        .map(|idx| locale.entries[idx].1)
}

pub fn text(language: Language, key: &str) -> &'static str {
    if let Some(value) = bundled_text(language, key) {
        return value;
    }
    let (zh, en) = match key {
        "archive.back" => ("返回", "Back"),
        "archive.destination" => ("目标文件夹：", "Destination:"),
        "archive.error" => ("无法读取安装包", "Cannot read package"),
        "archive.extract" => (
            "将全部文件解压到普通文件夹：",
            "Extract all files to a normal folder:",
        ),
        "archive.extract_all" => ("解压全部", "Extract all"),
        "archive.filter" => ("筛选：", "Filter:"),
        "archive.install" => ("返回安装", "Install..."),
        "archive.title" => ("安装包查看器", "Package viewer"),
        "browse" => ("浏览…", "Browse…"),
        "common.close" => ("关闭", "Close"),
        "custom.format" => ("目录格式：", "Folder format:"),
        "custom.instance" => ("实例目录：", "Instance folder:"),
        "custom.register" => (
            "把这个目录注册给启动器",
            "Register this folder with the launcher",
        ),
        "data.absolute" => (
            "请选择绝对路径的数据文件夹（不能是磁盘根目录）。",
            "Choose an absolute data folder, not a filesystem root.",
        ),
        "data.extra_store" => (
            "额外注册一个实例目录",
            "Register an additional instance folder",
        ),
        "data.help" => (
            "这个选项决定游戏实例放在哪里，以及能否被 PCL/HMCL 识别。",
            "This controls where game instances are stored and whether PCL/HMCL can discover them.",
        ),
        "data.invalid" => (
            "数据目录包含无效字符。",
            "The data folder contains invalid characters.",
        ),
        "data.outside" => (
            "数据目录须位于程序安装目录之外；如需随程序保存，请选择便携模式。",
            "Keep data outside the install folder, or use portable mode.",
        ),
        "data.parent" => ("数据目录不能包含 ..", "The data folder cannot contain .."),
        "data.path" => ("启动器数据目录：", "Launcher data folder:"),
        "data.path_help" => (
            "保存设置、账号、缓存及默认实例。可选择已有数据目录；修改路径不会自动搬迁旧数据。",
            "Stores settings, accounts, cache and default instances. Existing data can be used here; changing the path does not move old data automatically.",
        ),
        "data.portable_path" => ("便携数据目录：", "Portable data folder:"),
        "data.required" => ("请选择实例目录", "Select a game directory"),
        "data.reset" => ("恢复默认", "Reset to default"),
        "data.system_path" => ("系统数据目录：", "System data folder:"),
        "data.title" => ("启动器数据和实例目录", "Launcher data and instance folders"),
        "extract.button" => ("开始解压", "Extract"),
        "extract.help" => (
            "正在将文件解压到你选择的目录，不会登记安装状态。",
            "Files are being extracted to the selected folder without registering an installation.",
        ),
        "extract.options" => (
            "自解压选项：便携模式和快捷方式将在解压后应用。",
            "Self-extract options: portable mode and shortcuts are applied after extraction.",
        ),
        "extract.title" => ("正在解压安装包", "Extracting package"),
        "first.complete" => (
            "只有安装向导成功完成后，安装才会被记录。",
            "The installation is recorded only after the wizard completes successfully.",
        ),
        "first.extract" => ("只解压文件", "Extract files only"),
        "first.install" => ("安装 LunaLauncher", "Install LunaLauncher"),
        "first.intro" => (
            "推荐直接安装；也可以只解压文件，或先查看压缩包内容。",
            "Install it directly, extract the files manually, or inspect the archive first.",
        ),
        "first.leave" => (
            "如果中途关闭，下次打开仍会回到这个选择页面。",
            "If you close this window, the choice page will be shown again next time.",
        ),
        "first.ready" => (
            "个文件已经准备好查看。",
            "archive entries are ready to inspect.",
        ),
        "first.subtitle" => (
            "请选择要如何处理这个安装包。",
            "Choose what to do with this installer package.",
        ),
        "first.title" => ("打开 LunaLauncher 安装包", "Open LunaLauncher package"),
        "first.view" => ("查看安装包内容", "View package contents"),
        "folder.back" => ("返回", "Back"),
        "folder.cancel" => ("取消", "Cancel"),
        "folder.drives" => ("驱动器", "Drives"),
        "folder.empty" => ("没有子文件夹", "No subfolders"),
        "folder.error" => ("无法打开此位置", "Cannot open this location"),
        "folder.go" => ("前往", "Go"),
        "folder.loading" => ("正在读取…", "Loading…"),
        "folder.paste" => ("粘贴", "Paste"),
        "folder.placeholder" => ("输入或粘贴文件夹路径", "Type or paste a folder path"),
        "folder.refresh" => ("刷新", "Refresh"),
        "folder.select" => ("选择此文件夹", "Select this folder"),
        "folder.title" => ("选择文件夹", "Choose a folder"),
        "folder.up" => ("上一级", "Up"),
        "footer.open_archive" => (
            "用压缩软件打开当前文件",
            "Open current file with archive manager",
        ),
        "footer.open_failed" => ("无法打开压缩软件", "Could not open archive manager"),
        "footer.opened" => ("已打开压缩软件。", "Archive manager opened."),
        "footer.view" => ("查看安装包内容", "View package contents"),
        "home.browse" => ("浏览其他安装目录…", "Browse for another installation…"),
        "home.new" => ("新建安装", "New installation"),
        "home.new_hint" => (
            "新建安装使用空目录，不会覆盖已有安装。",
            "A new installation requires an empty folder and leaves existing copies untouched.",
        ),
        "home.portable" => ("便携", "Portable"),
        "home.select" => (
            "选择要更新或修复的安装，或新建一份独立安装。",
            "Select a copy to update or repair, or install a new copy.",
        ),
        "home.title" => ("安装 LunaLauncher", "Set up LunaLauncher"),
        "home.update" => ("更新或修复", "Update or repair"),
        "install.archive" => ("查看安装包", "View package"),
        "install.back" => ("返回", "Back"),
        "install.button" => ("开始安装", "Install"),
        "install.directory" => ("安装到：", "Install to:"),
        "install.empty" => (
            "新建安装必须使用空目录。更新现有安装请返回首页选择更新或修复。",
            "New installations require an empty directory. To update an existing copy, choose Update or Repair.",
        ),
        "install.required" => ("请选择安装目录", "Choose an installation directory"),
        "install.shell_dir" => (
            "原版/HMCL/PCL 模式会把文件放进当前 shell 目录下的 LunaLauncher 子目录。",
            "Vanilla/HMCL/PCL mode puts the files in a LunaLauncher subfolder beside this shell.",
        ),
        "install.subtitle" => (
            "跟随下面几个步骤完成安装，默认设置适合大多数用户。",
            "Follow these steps. The recommended defaults work for most users.",
        ),
        "install.title" => ("安装 LunaLauncher", "Install LunaLauncher"),
        "install.ui" => ("启动时打开：", "Open on launch:"),
        "language" => ("语言", "Language"),
        "language.switch" => ("English", "简体中文"),
        "repair.title" => ("修复启动器", "Repair launcher"),
        "repair.pick" => ("选择 LunaLauncher 安装包 (.exe)", "Choose LunaLauncher Setup (.exe)"),
        "repair.hint" => ("选择可信的 LunaLauncher 安装包。同版本可修复程序文件，新版本会先询问是否升级。", "Choose a trusted LunaLauncher Setup. The same version repairs files. A newer version prompts for an upgrade."),
        "repair.check" => ("检查安装包", "Check package"),
        "repair.invalid" => ("请选择包含完整安装文件的 LunaLauncher Setup.exe。", "Choose a LunaLauncher Setup.exe containing the full package."),
        "backups.title" => ("管理备份", "Manage backups"),
        "backups.empty" => ("当前安装没有可管理的更新备份。", "No update backups found for this installation."),
        "backups.keep" => ("选中除最新外的备份", "Select all except latest"),
        "backups.clear" => ("取消全选", "Clear selection"),
        "backups.latest" => ("最新", "Latest"),
        "backups.delete" => ("删除所选", "Delete selected"),
        "backups.confirm" => ("永久删除以下程序备份？删除后无法恢复。", "Permanently delete these program backups? This cannot be undone."),
        "backups.yes" => ("确认永久删除", "Delete permanently"),
        "backups.deleting" => ("正在删除备份…", "Deleting backups…"),
        "backups.total" => ("共 {n} 份 · {size} MiB", "{n} backups · {size} MiB"),
        "launch.choose" => ("选择启动界面", "Choose your launcher"),
        "migration.confirm" => (
            "我已核对目录和隔离设置",
            "I have checked these directories and isolation settings",
        ),
        "migration.hint" => (
            "仅保存目录选择，保留原游戏文件和启动器。新实例默认隔离。",
            "Keep existing game files and launchers. New instances use isolation by default.",
        ),
        "migration.isolated" => ("隔离", "Isolated"),
        "migration.scan" => ("重新探测", "Scan again"),
        "migration.shared" => ("共享", "Shared"),
        "migration.title" => ("迁移预览", "Migration preview"),
        "mode.custom" => ("自定义", "Custom"),
        "mode.custom.help" => (
            "手动选择便携模式、实例目录和兼容格式。",
            "Choose portable mode, the instance folder, and its compatibility format yourself.",
        ),
        "mode.extract" => ("自解压", "Self-extract"),
        "mode.extract.help" => (
            "只解压安装包，不登记为已安装程序；可以选择便携模式和快捷方式。",
            "Extract the package without registering an installed application; portable mode and shortcuts are optional.",
        ),
        "mode.mmc" => ("MMC / Prism", "MMC / Prism"),
        "mode.mmc.help" => (
            "标准安装模式：程序与数据分开存放，数据目录可修改，不把程序目录注册为实例目录；同时提供卸载、协议和文件关联。",
            "Standard installer mode: keep binaries and data separate, choose a data folder, and include the uninstaller, URL handlers, and file associations.",
        ),
        "mode.vanilla" => ("原版 / HMCL / PCL", "Vanilla / HMCL / PCL"),
        "mode.vanilla.help" => (
            "适合从 PCL/HMCL 迁移：探测已有游戏目录，核对各版本的隔离设置后再安装。",
            "For PCL/HMCL migration: detect existing game folders and review each version’s directory mode before installing.",
        ),
        "portable" => (
            "开启便携模式（UserData 放在启动器目录）",
            "Enable portable mode (put UserData beside the launcher)",
        ),
        "progress.details" => ("详细日志：", "Detailed log:"),
        "progress.done" => ("已完成", "Completed"),
        "progress.extract" => ("正在解压", "Extracting files"),
        "progress.extracted" => (
            "已解压 {count} 个文件，未登记安装。",
            "Extracted {count} files. No installation was registered.",
        ),
        "progress.extracting" => ("正在解压 LunaLauncher...", "Extracting LunaLauncher..."),
        "progress.failed" => ("操作失败", "Operation failed"),
        "progress.install" => ("正在安装", "Installing"),
        "progress.installed" => ("已安装 {count} 个文件。", "Installed {count} files."),
        "progress.installing" => ("正在安装 LunaLauncher...", "Installing LunaLauncher..."),
        "setup.title" => ("LunaLauncher 安装程序", "LunaLauncher Setup"),
        "shortcuts.desktop" => ("创建桌面快捷方式", "Create desktop shortcut"),
        "shortcuts.path" => (
            "将 LunaLauncher 添加到当前用户的 PATH",
            "Add LunaLauncher to the current user's PATH",
        ),
        "shortcuts.start" => ("创建开始菜单快捷方式", "Create Start Menu shortcut"),
        "status.ready" => ("准备安装", "Ready to install"),
        "step.data" => ("3. 数据和实例目录", "3. Data and instance folders"),
        "step.location" => ("1. 安装位置", "1. Install location"),
        "step.shortcuts" => ("4. 快捷方式", "4. Shortcuts"),
        "step.ui" => ("2. 启动界面", "2. Launcher UI"),
        "ui.both" => ("每次启动时询问", "Ask every time"),
        "ui.classic" => ("Classic UI（经典界面）", "Classic UI"),
        "ui.help" => (
            "两个启动程序都会安装；选择界面决定 shell 启动时的行为。",
            "Both launchers are installed; this choice controls shell startup behavior.",
        ),
        "ui.neo" => ("NeoUI（新界面）", "NeoUI"),
        "ui.preview" => ("界面预览：", "UI preview:"),
        "uninstall.title" => ("卸载 LunaLauncher", "Uninstall LunaLauncher"),
        "uninstall.confirm" => ("确定要卸载此安装吗？", "Uninstall this copy of LunaLauncher?"),
        "uninstall.keep" => ("默认保留所有用户数据。", "All user data is kept by default."),
        "uninstall.purge" => ("同时删除此安装的便携 UserData", "Also delete this installation’s portable UserData"),
        "uninstall.scope" => ("系统和自定义数据目录将保留。", "System and custom data folders will be kept."),
        "uninstall.warning" => ("永久删除便携 UserData？", "Permanently delete portable UserData?"),
        "uninstall.loss" => ("以下文件夹中的所有内容（包括实例和存档）都将永久删除。请先备份。", "Everything in the folder below, including instances and saved worlds, will be permanently deleted. Back it up first."),
        "uninstall.start" => ("卸载", "Uninstall"),
        "uninstall.next" => ("继续", "Continue"),
        "uninstall.delete" => ("卸载并永久删除数据", "Uninstall and permanently delete data"),
        "uninstall.back" => ("返回", "Back"),
        "uninstall.cancel" => ("取消", "Cancel"),
        "uninstall.running" => ("正在卸载 LunaLauncher…", "Uninstalling LunaLauncher…"),
        "uninstall.failed" => ("卸载未完成", "Uninstall incomplete"),
        "uninstall.interrupted" => ("卸载任务意外中断。", "The uninstall task stopped unexpectedly."),
        "uninstall.retry" => ("重试", "Retry"),
        "uninstall.done" => ("LunaLauncher 已卸载", "LunaLauncher has been uninstalled"),
        "uninstall.kept" => ("已保留用户数据。", "Your user data was kept."),
        "uninstall.close" => ("关闭", "Close"),
        "update.admin" => ("使用管理员权限重试", "Retry as administrator"),
        "update.admin_failed" => ("管理员重试失败", "Administrator retry failed"),
        "update.admin_start_failed" => {
            ("无法启动管理员重试", "Could not start administrator retry")
        }
        "update.apply" => ("更新", "Update"),
        "update.busy" => (
            "请先关闭占用程序。管理员权限无法解除文件占用。",
            "Close programs using this installation. Elevation cannot release open files.",
        ),
        "update.declined" => (
            "已取消管理员授权，可以再次重试。",
            "Administrator approval was cancelled. You can retry.",
        ),
        "update.error" => ("无法继续更新", "Unable to continue the update"),
        "update.exit" => (
            "请先退出此安装的启动器及其游戏。",
            "Close this launcher and its games first.",
        ),
        "update.failed" => ("更新失败", "Update failed"),
        "update.keep" => (
            "更新将保留实例和设置。",
            "Your instances and settings will be kept.",
        ),
        "update.prepare" => ("准备更新…", "Preparing update…"),
        "update.repair" => ("修复", "Repair"),
        "update.repair_hint" => (
            "修复将重新安装程序文件，保留实例和设置。",
            "Repair reinstalls program files and keeps your instances and settings.",
        ),
        "update.repairing" => ("正在修复 LunaLauncher", "Repairing LunaLauncher"),
        "update.retry" => ("已关闭占用程序，重试", "Retry after closing programs"),
        "update.retry_hint" => (
            "请先退出该启动器及其游戏。",
            "Close this launcher and its games before retrying.",
        ),
        "update.running" => ("正在更新 LunaLauncher", "Updating LunaLauncher"),
        "update.start" => ("正在启动更新程序…", "Starting the updater…"),
        "update.checking" => ("正在检查安装版本…", "Checking installed version…"),
        "update.title" => ("LunaLauncher 更新", "LunaLauncher Update"),
        "update.wait" => (
            "正在等待管理员更新完成…",
            "Waiting for the administrator update…",
        ),
        "wizard.back" => ("上一步", "Back"),
        "wizard.data" => ("数据", "Data"),
        "wizard.data_title" => ("配置数据和实例目录", "Configure data and instance folders"),
        "wizard.extract" => ("解压", "Extract"),
        "wizard.location" => ("路径", "Location"),
        "wizard.location_help" => (
            "程序文件会安装到下面的目录。用户数据和实例目录由下一步决定。",
            "Program files go in this folder. The next step controls user data and instances.",
        ),
        "wizard.location_title" => ("选择安装路径", "Choose an install location"),
        "wizard.method" => ("安装方式", "Install mode"),
        "wizard.method_help" => (
            "选择启动器数据和实例目录的布局。之后仍可返回修改。",
            "Choose how launcher data and instance folders are laid out. You can go back and change it later.",
        ),
        "wizard.method_title" => ("选择安装方式", "Choose an install mode"),
        "wizard.next" => ("下一步", "Next"),
        "wizard.review" => ("确认", "Confirm"),
        "wizard.review_title" => ("确认安装选项", "Confirm installation options"),
        "wizard.shortcut_summary" => (
            "快捷方式（桌面 / 开始菜单）：",
            "Shortcuts (desktop / Start menu):",
        ),
        "wizard.shortcuts" => ("快捷方式", "Shortcuts"),
        "wizard.shortcuts_help" => (
            "安装完成后可以从桌面或开始菜单启动 LunaLauncher。",
            "After installation, launch LunaLauncher from the desktop or Start menu.",
        ),
        "wizard.shortcuts_title" => ("选择快捷方式", "Choose shortcuts"),
        "wizard.ui" => ("界面", "UI"),
        "wizard.ui_help" => (
            "先选择安装后默认打开的界面；两个界面都会随安装包一起安装。",
            "Choose which interface opens by default. Both interfaces are installed with the package.",
        ),
        "wizard.ui_title" => ("选择启动界面", "Choose the launcher UI"),
        _ => return "?",
    };
    match language {
        Language::SimplifiedChinese => zh,
        Language::English | Language::Bundled(_) => en,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn setup_language_round_trip() {
        for lang in [Language::English, Language::SimplifiedChinese] {
            assert_eq!(Language::from_locale(lang.code()), Some(lang));
            assert!(text(lang, "progress.installed").contains("{count}"));
            assert!(text(lang, "progress.extracted").contains("{count}"));
        }
        assert_eq!(
            Language::from_locale("zh_CN.UTF-8"),
            Some(Language::SimplifiedChinese)
        );
        assert_eq!(Language::from_locale("EN-us"), Some(Language::English));
        assert_eq!(Language::from_locale("xx-XX"), None);
        let available = Language::available();
        assert!(available.len() >= 2);
        let mut cur = available[0];
        for _ in 0..available.len() {
            cur = cur.next();
        }
        assert_eq!(cur, available[0]);
    }
}
