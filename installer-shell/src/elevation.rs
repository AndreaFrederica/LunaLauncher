use std::{ffi::{OsStr, OsString}, io, os::windows::ffi::OsStrExt, path::Path, ptr};

use windows_sys::Win32::{
    Foundation::{CloseHandle, ERROR_CANCELLED, HANDLE, HWND, WAIT_OBJECT_0},
    Security::{GetTokenInformation, TOKEN_ELEVATION, TOKEN_QUERY, TokenElevation},
    System::Threading::{GetCurrentProcess, GetExitCodeProcess, INFINITE, OpenProcessToken, WaitForSingleObject},
    UI::{Shell::{SEE_MASK_NOCLOSEPROCESS, SEE_MASK_NOASYNC, SHELLEXECUTEINFOW, ShellExecuteExW}, WindowsAndMessaging::SW_SHOWNORMAL},
};

struct Handle(HANDLE);

impl Drop for Handle {
    fn drop(&mut self) {
        unsafe { CloseHandle(self.0) };
    }
}

pub(crate) fn is_elevated() -> io::Result<bool> {
    let mut token = ptr::null_mut();
    if unsafe { OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) } == 0 {
        return Err(io::Error::last_os_error());
    }
    let token = Handle(token);
    let mut elevation = TOKEN_ELEVATION::default();
    let mut returned = 0;
    if unsafe {
        GetTokenInformation(token.0, TokenElevation, (&mut elevation as *mut TOKEN_ELEVATION).cast(),
            std::mem::size_of_val(&elevation) as u32, &mut returned)
    } == 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(elevation.TokenIsElevated != 0)
}

pub(crate) fn run_and_wait(executable: &Path, args: &[OsString], owner: isize) -> io::Result<Option<u32>> {
    let executable: Vec<_> = executable.as_os_str().encode_wide().chain([0]).collect();
    let verb: Vec<_> = "runas".encode_utf16().chain([0]).collect();
    let parameters = command_line(args);
    let mut request = SHELLEXECUTEINFOW {
        cbSize: std::mem::size_of::<SHELLEXECUTEINFOW>() as u32,
        fMask: SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC,
        hwnd: owner as HWND,
        lpVerb: verb.as_ptr(),
        lpFile: executable.as_ptr(),
        lpParameters: parameters.as_ptr(),
        nShow: SW_SHOWNORMAL,
        ..Default::default()
    };
    if unsafe { ShellExecuteExW(&mut request) } == 0 {
        let error = io::Error::last_os_error();
        return if error.raw_os_error() == Some(ERROR_CANCELLED as i32) { Ok(None) } else { Err(error) };
    }
    if request.hProcess.is_null() {
        return Err(io::Error::other("Windows did not return an elevated updater process"));
    }
    let process = Handle(request.hProcess);
    let mut code = 0;
    if unsafe { WaitForSingleObject(process.0, INFINITE) } != WAIT_OBJECT_0
        || unsafe { GetExitCodeProcess(process.0, &mut code) } == 0
    {
        return Err(io::Error::last_os_error());
    }
    Ok(Some(code))
}

fn command_line(args: &[OsString]) -> Vec<u16> {
    let mut line = Vec::new();
    for arg in args {
        if !line.is_empty() {
            line.push(b' ' as u16);
        }
        quote_argument(arg, &mut line);
    }
    line.push(0);
    line
}

fn quote_argument(arg: &OsStr, line: &mut Vec<u16>) {
    const BACKSLASH: u16 = b'\\' as u16;
    const QUOTE: u16 = b'"' as u16;
    line.push(QUOTE);
    let mut backslashes = 0;
    for ch in arg.encode_wide() {
        if ch == BACKSLASH {
            backslashes += 1;
        } else {
            if ch == QUOTE {
                backslashes = 2 * backslashes + 1;
            }
            line.extend(std::iter::repeat_n(BACKSLASH, backslashes));
            backslashes = 0;
            line.push(ch);
        }
    }
    line.extend(std::iter::repeat_n(BACKSLASH, 2 * backslashes));
    line.push(QUOTE);
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{os::windows::ffi::OsStringExt, slice};
    use windows_sys::Win32::{Foundation::LocalFree, UI::Shell::CommandLineToArgvW};

    #[test]
    fn preserves_windows_arguments_across_elevation() {
        let args: Vec<OsString> = [
            "Setup.exe", "--install-dir", r"\\?\C:\便携安装 (2)\LunaLauncher\",
            "--payload", r#"C:\Install Files\package.zip"#, r#"a\"b"#, "",
        ].into_iter().map(Into::into).collect();
        let mut count = 0;
        let parsed = unsafe { CommandLineToArgvW(command_line(&args).as_ptr(), &mut count) };
        assert!(!parsed.is_null());
        let parsed_args = unsafe { slice::from_raw_parts(parsed, count as usize) }
            .iter().map(|&arg| {
                let len = (0..).find(|&index| unsafe { *arg.add(index) } == 0).unwrap();
                OsString::from_wide(unsafe { slice::from_raw_parts(arg, len) })
            }).collect::<Vec<_>>();
        unsafe { LocalFree(parsed.cast()) };
        assert_eq!(parsed_args, args);
    }
}
