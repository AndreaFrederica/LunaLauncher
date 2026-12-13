# Settings audit: Luna cb2a6215d

Compared the union of `launcher/settings/` at Luna, 9a9e8573a (11), 9e44e925e (12a) and 9119acc19 (12b). The two 12 trees are identical here. Differences below are relative to unmodified Luna, not individual merge commit patches.

| File | 11 | 12a and 12b | Decision |
| --- | --- | --- | --- |
| INIFile.cpp | Same | Diagnostics, parser types, Qt cleanup, WideBar migration removed | Port path and operation logging (e7dbdf348) and index widths. Keep Qt guards and WideBar decoding. Log unexpected save format errors before asserting. |
| INIFile.h | Same | Const reference parameters | Keep Luna signatures; no ABI churn for a cleanup. |
| INISettingsObject.cpp | In-place load, no bootstrap resume | Also suppress replay saves, assert lock pairing, trace saves | Adapt 1ec58e1d1 and dc74e8acd. Keep temporary load and swap so removed keys disappear and failed reads leave state intact. Guard writes separately from suspension. Resume via doSave and clear pending only on success. |
| INISettingsObject.h | No resumeSaveWithoutFlush | Same as 11 | Keep bootstrap API and add private replay flag. |
| JSONSettingsObject.cpp | Absent | Absent | Keep Luna instance JSON, coercion, alias cleanup and save behavior. |
| JSONSettingsObject.h | Absent | Absent | Keep Luna backend API. |
| OverrideSetting.cpp | Same | Same | Keep override selection. |
| OverrideSetting.h | Same | Same | No change. |
| PassthroughSetting.cpp | Same | Same | Keep target routing. |
| PassthroughSetting.h | Same | Same | No change. |
| Setting.cpp | Same | Compare stored value before emitting | Skip b9b97f134 and 8e159ca60 as a pair. Explicit defaults remain writable. Same-value sets must still notify and allow alias cleanup. |
| Setting.h | Same | Adds retrieve helper | Not needed without event filtering. |
| SettingsObject.cpp | No importSettings | Same as 11 | Keep locked alias-aware import, reload via virtual set(get()), and both signal connections for each event. |
| SettingsObject.h | No INI forward declaration, importSettings or settingIds | Same as 11 | Retain Luna registration and import API. |

## Cross-module follow-up

- Application: audit bootstrap suspension, import locks and callback re-entry before adopting 89ebe1cdf pairing assertions. Keep resumeSaveWithoutFlush. Review AdditionalInstanceDirs JSON migration (#6591) at its readers and writers, not in generic INI parsing.
- MainWindow and instance pages still consume WideBarVisibility_*; do not drop old byte-array conversion with 3d006bd0b. Check Qt baseline separately before removing compatibility branches.
- MinecraftInstance, ModFolderModel and ResourceFolderModel_test: review separate mods/coremods/nilmods keys (#6645). No settings backend delta.
- Audit observers before any event deduplication. During synchronous INI replay, even callback edits to this object stay in memory until another save; a pre-existing pending flag is not a snapshot of pre-reload values. Verify callers do not depend on an immediate write. JSON and passthrough writes to other objects are not guarded here.

## Verification boundary

Static comparison only. No build or runtime tests. Check file timestamps and signal counts on reload, failed reads, removed keys, explicit defaults, aliases, reset, bootstrap without flush, suspended reload with and without pending writes, failed flush retry, and read-only or malformed file diagnostics.
