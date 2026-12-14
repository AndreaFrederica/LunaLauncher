# Windows Setup UI migration

The release Setup must switch all application-owned windows to CPUI together.
This includes update confirmation, informational notices, error messages, and
folder selection. Windows UAC consent remains owned by the operating system.
Keep the archive, migration, installation, update and rollback engines unchanged
by the presentation migration.

## Interface

- Use a compact LunaLauncher header, a single content column, and stable Back,
  Cancel and primary action positions. Follow the Windows light/dark setting.
- Start with installation discovery. List each installed copy by type and full
  path, including valid adjacent portable copies regardless of Setup filename.
  Keep New installation and Browse available; never automatically select or
  modify an installation.
- Separate target selection from update confirmation. Show installed and package
  versions, explicitly name same-version repair, and disable downgrades.
- Use a consistent step indicator for UI selection, layout, location, data,
  shortcuts and review. Preserve all Classic, NeoUI, MMC, PCL/HMCL, custom and
  extraction options, including migration preview and conflict decisions.
- Keep progress and failure in the same layout. Show the actionable error near
  retry; move detailed logs into an expandable section. Keep process-lock retry
  distinct from administrator retry.
- Apply the same theme to completion, the Classic/NeoUI launch chooser, and the
  archive viewer. Keep folder selection inside the same CPUI visual system and
  do not introduce a WebView.

## Release checks

- Verify keyboard navigation, Chinese and English, long paths, and 100%, 150%
  and 200% display scaling. Inspect light and dark appearances.
- Run install, extract, repair and update against disposable directories. Check
  cancellation, rollback, target-scoped retry and two independent portable copies.
- Build the release shell with the existing static CRT settings. Check that the
  shipped shell has no egui/eframe/glow/wgpu dependency or graphics context.
- Compare both the shell and the complete Setup with the same payload, then test
  first launch on clean Windows before handing off the new EXE.
