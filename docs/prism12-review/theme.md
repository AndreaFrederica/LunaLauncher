# Classic theme smoke comparison — 2026-12-13

Both original scripts failed on both installations (exit 1): `theme_system_smoke.py:69` and `theme_widgets_smoke.py:121` expected `requiresRestart` after successful apply. This is not a new-only regression.

Compared `launcher/ui/themes/AppearanceService.cpp` in both trees. The diff concerns ManagedBackground / JsonCatPack creation, not the transaction logic. In the review tree:

- `state()` (588–598) derives restart from pending. `apply()` (898–944) merges changes, clears pending, renders immediately, updates effective and lastKnownGood, increments revision and persists. Tests check the merged configuration immediately and after fresh process starts.
- Safe startup (853–865) keeps the saved request pending over a system theme. `undoPending()` (946–969) adopts the effective configuration, not the previous hot-applied theme. The system fixture checks pending, protected removal, undo and normal restart, then releases the package. Interrupted initialization is checked against the saved lastKnownGood.

## Reproduction and results

From the review root, copy each entire installation (`install-release`, `../../luna11-base/PrismLauncher/install-release`) to its own temporary runtime directory with `shutil.copytree`. Against each copy run the same review scripts with separate temporary profiles:

```text
python -B tests/theme_system_smoke.py --exe <runtime>/lunalauncher-cli.exe
python -B tests/theme_widgets_smoke.py --exe <runtime>/lunalauncher-cli.exe
```

All four corrected runs exited 0. See [theme-runtime.json](theme-runtime.json) for CLI and script SHA-256 values and stdout. Default offline, offscreen sidecar tests only; no online provider, preview capture, external real-theme or native gallery runs. No build.
