use std::path::PathBuf;

use anyhow::Result;
use luna_installer_shell::{config::EntryPoint, sfx::PayloadSource, update::{self, LocalUpdate}};

#[derive(Clone)]
pub(crate) struct UpdateJob {
    pub source: PayloadSource,
    pub target: PathBuf,
    pub data: Option<PathBuf>,
    pub entry: Option<EntryPoint>,
    pub launch: bool,
    pub action: Option<LocalUpdate>,
}

impl UpdateJob {
    // Resolve relative arguments before changing the process-wide working directory.
    // A shell started from UserData can otherwise block its own directory swap.
    #[cfg(windows)]
    pub fn prepare(mut self) -> Result<Self> {
        self.target = self.target.canonicalize()?;
        self.source.path = std::path::absolute(&self.source.path)?;
        if std::env::current_dir()?.canonicalize()?.starts_with(&self.target) {
            let parent = self.target.parent().ok_or_else(|| anyhow::anyhow!("invalid installation root"))?;
            std::env::set_current_dir(parent)?;
        }
        Ok(self)
    }

    pub fn execute(&self, elevated_retry: bool, progress: &mut dyn FnMut(f32, &str)) -> Result<()> {
        let result = update::apply_with_progress(
            &self.source, &self.target, self.data.as_deref(), self.entry,
            self.launch && !elevated_retry, self.action, !elevated_retry, progress,
        );
        if let Err(error) = &result {
            self.record_failure(error);
        }
        result
    }

    pub fn record_failure(&self, error: &anyhow::Error) {
        use std::io::Write;
        if let Some(data) = &self.data {
            let _ = std::fs::write(data.join(".prism_launcher_update.fail"), format!("{error:#}"));
            if let Ok(mut log) = std::fs::OpenOptions::new().create(true).append(true)
                .open(data.join("logs/prism_launcher_update.log"))
            {
                let _ = writeln!(log, "Update failed: {error:#}");
            }
        }
    }

    #[cfg(windows)]
    pub fn worker_args(&self, executable: &std::path::Path) -> Result<Vec<std::ffi::OsString>> {
        let mut args = vec!["--update".into(), "--install-dir".into(), self.target.as_os_str().into()];
        if self.source.path.canonicalize()? != executable.canonicalize()? {
            args.extend(["--payload".into(), self.source.path.canonicalize()?.into_os_string()]);
        }
        if let Some(data) = &self.data {
            args.extend(["--data-root".into(), data.as_os_str().into()]);
        }
        if let Some(entry) = self.entry {
            let entry = match entry {
                EntryPoint::Classic => "classic",
                EntryPoint::Neo => "neo",
                EntryPoint::Both => "both",
            };
            args.extend(["--restart-entry".into(), entry.into()]);
        }
        if let Some(action) = self.action {
            let (flag, version) = match action {
                LocalUpdate::UpgradeTo(version) => ("--upgrade-to", version),
                LocalUpdate::Repair(version) => ("--repair-version", version),
            };
            args.extend([flag.into(), version.to_string().into()]);
        }
        if !self.launch {
            args.push("--no-launch".into());
        }
        Ok(args)
    }
}
