# Windows QtGui font fallback patch

Luna builds the Windows x64 Release QtGui overlay from Qt 6.10.1 source with MSVC 2022. The versioned patch in this directory is the source of truth. Keep the Qt SDK unchanged. The downloaded archives, extracted source, build tree and test executable live under `.cache/qtfont/`.

## Build and verify

From the repository root with the usual Windows Pixi and MSVC prerequisites installed, run

```powershell
pixi run install_qt release
pixi run qt-fonts
```

`scripts/qt_font_patch.py` checks the pinned SHA-256 hashes of Qt Base and Vulkan Headers, applies the patch with Git, builds `Gui` and checks that every SDK QtGui export is present. `qt-fonts` also runs `font_probe.cpp` against the resulting DLL. The probe exercises font lists, mixed-script layout, missing characters and repeated runs. Installed fonts affect the available glyphs and timings.

After installing the launcher into its staging directory, `pixi run deploy release` copies `.cache/qtfont/build/bin/Qt6Gui.dll` over the staged runtime after `windeployqt`. Deployment can reuse a validated build and does not run the probe. Run `qt-fonts` explicitly when changing this patch. Keep standalone DLL test archives in release assets outside Git.

## Updating Qt

Check which fixes have landed upstream. Rebase the remaining changes against pristine Qt Base sources with `a/src/...` and `b/src/...` paths and LF line endings. Update the version guard, archive digest and patch filename together. Use a fresh `.cache/qtfont` directory for a new Qt version. Recheck exports, run the probe and launch the staged application with both Fluent themes. Export checks alone cannot detect private ABI layout changes.
