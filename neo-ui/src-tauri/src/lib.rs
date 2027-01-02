// SPDX-License-Identifier: MPL-2.0
#[cfg(target_os = "android")]
mod android;
#[cfg(target_os = "android")]
mod appearance_media;

#[cfg(target_os = "android")]
#[tauri::mobile_entry_point]
pub fn run() {
    android::run();
}
