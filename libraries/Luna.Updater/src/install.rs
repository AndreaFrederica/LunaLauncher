// SPDX-License-Identifier: GPL-3.0-only
use crate::{catalog::Release, config::Config, log};
use anyhow::{Context, Result, ensure};
use sha2::{Digest, Sha256};
#[cfg(unix)]
use std::time::{Duration, Instant};
use std::{fs, path::Path, process::Command};

pub fn verified(path: &Path, r: &Release) -> Result<bool> {
    if !path.exists() {
        return Ok(false);
    }
    let info = path.symlink_metadata()?;
    ensure!(info.is_file(), "Invalid package path");
    if info.len() != r.size {
        return Ok(false);
    }
    let mut hash = Sha256::new();
    std::io::copy(&mut fs::File::open(path)?, &mut hash)?;
    Ok(format!("{:x}", hash.finalize()) == r.hash)
}
#[cfg(windows)]
fn wait(pid: u32) -> Result<()> {
    use windows_sys::Win32::{
        Foundation::{CloseHandle, ERROR_INVALID_PARAMETER, WAIT_OBJECT_0},
        System::Threading::{OpenProcess, PROCESS_SYNCHRONIZE, WaitForSingleObject},
    };
    unsafe {
        let process = OpenProcess(PROCESS_SYNCHRONIZE, 0, pid);
        if process.is_null() {
            let err = std::io::Error::last_os_error();
            if err.raw_os_error() == Some(ERROR_INVALID_PARAMETER as i32) {
                return Ok(());
            }
            return Err(err.into());
        }
        let result = WaitForSingleObject(process, 120000);
        CloseHandle(process);
        ensure!(
            result == WAIT_OBJECT_0,
            "Timed out waiting for launcher exit"
        );
    }
    Ok(())
}
#[cfg(unix)]
fn wait(pid: u32) -> Result<()> {
    let started = Instant::now();
    loop {
        if unsafe { libc::kill(pid as i32, 0) } != 0
            && std::io::Error::last_os_error().raw_os_error() == Some(libc::ESRCH)
        {
            return Ok(());
        }
        ensure!(
            started.elapsed() < Duration::from_secs(120),
            "Timed out waiting for launcher exit"
        );
        std::thread::sleep(Duration::from_millis(200));
    }
}
pub fn apply(c: &Config, r: &Release, package: &Path) -> Result<()> {
    if let Some(pid) = c.pid {
        wait(pid)?;
    }
    let temp = tempfile::Builder::new().prefix("luna-install-").tempdir()?;
    let staged = temp.path().join(&r.asset);
    fs::copy(package, &staged)?;
    ensure!(verified(&staged, r)?, "Staged package hash mismatch");
    #[cfg(windows)]
    {
        // Setup waits for all processes in this installation, including this updater.
        Command::new(&staged)
            .current_dir(temp.path())
            .arg("--update")
            .arg("--install-dir")
            .arg(&c.bin)
            .arg("--data-root")
            .arg(&c.data)
            .arg("--restart-entry")
            .arg(&c.entry)
            .spawn()
            .context("Cannot start Setup")?;
        log(&format!("Setup runtime: {}", temp.keep().display()));
    }
    #[cfg(target_os = "linux")]
    {
        let manifest = temp.path().join("manifest.json");
        fs::write(&manifest, r.manifest.to_string())?;
        let out = Command::new(c.bin.join("lunalauncher_install_worker"))
            .current_dir(temp.path())
            .arg(manifest)
            .arg(staged)
            .arg(&c.data)
            .arg(if c.has("headless") { "none" } else { &c.entry })
            .output()
            .context("Cannot launch Linux install worker")?;
        let msg = String::from_utf8_lossy(&out.stdout);
        log(&msg);
        ensure!(
            out.status.success(),
            "Linux install failed. {msg} {}",
            String::from_utf8_lossy(&out.stderr)
        );
    }
    #[cfg(target_os = "macos")]
    install_mac(c, r, &staged)?;
    Ok(())
}
#[cfg(target_os = "macos")]
fn install_mac(c: &Config, r: &Release, package: &Path) -> Result<()> {
    fn run(cmd: &mut Command) -> Result<String> {
        let out = cmd.output()?;
        let text = format!(
            "{}\n{}",
            String::from_utf8_lossy(&out.stdout),
            String::from_utf8_lossy(&out.stderr)
        );
        ensure!(
            out.status.success(),
            "{} failed: {text}",
            cmd.get_program().to_string_lossy()
        );
        Ok(text)
    }
    let app = c.bin.ancestors().nth(2).context("Invalid bundle")?;
    ensure!(
        app.extension().is_some_and(|x| x == "app")
            && !app.join("UserData").exists()
            && !app.join("portable.txt").exists(),
        "Update this portable app manually to preserve its data."
    );
    let parent = app.parent().context("Invalid bundle directory")?;
    let stage = tempfile::Builder::new()
        .prefix(".luna-stage-")
        .tempdir_in(parent)?;
    run(Command::new("/usr/bin/ditto")
        .args(["-x", "-k"])
        .arg(package)
        .arg(stage.path()))?;
    let next = stage.path().join("LunaLauncher.app");
    ensure!(!next.is_symlink(), "Invalid application bundle");
    run(Command::new("/usr/bin/codesign")
        .args(["--verify", "--deep", "--strict"])
        .arg(&next))?;
    let req = run(Command::new("/usr/bin/codesign")
        .args(["-d", "-r-"])
        .arg(app))?;
    let rule = req
        .lines()
        .find_map(|line| line.strip_prefix("designated => "))
        .context("Missing application identity")?;
    if !rule.starts_with("cdhash ") {
        run(Command::new("/usr/bin/codesign")
            .args(["--verify", "-R", rule])
            .arg(&next))?;
    }
    let output = run(Command::new(next.join("Contents/MacOS/lunalauncher")).arg("--version"))?;
    let expected = format!("LunaLauncher {}", crate::catalog::normalize(&r.version));
    ensure!(
        output.lines().any(|l| l.trim() == expected),
        "Application version mismatch"
    );
    let backup = tempfile::Builder::new()
        .prefix("LunaLauncher-backup-")
        .tempdir_in(parent)?
        .keep()
        .join("LunaLauncher.app");
    fs::rename(app, &backup)?;
    log(&format!("Backup: {}", backup.display()));
    if let Err(e) = fs::rename(next, app) {
        fs::rename(&backup, app)
            .with_context(|| format!("Restore {} manually", backup.display()))?;
        return Err(e.into());
    }
    if !c.has("headless") {
        run(Command::new("/usr/bin/open").arg(app))?;
    }
    Ok(())
}
