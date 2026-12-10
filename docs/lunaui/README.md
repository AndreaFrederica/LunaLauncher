# LunaUI Custom Panel Development

This document describes the `lunaui` custom panel system used by Luna Launcher instances.

## Overview

- Location: `<instance-root>/lunaui`
- Loader behavior:
  - Recursively scans `*.json` and `*.js`
  - Skips `state.json`
  - Executes each JS file in QuickJS
- Panel data sources:
  - JS: define `getTabs(state, ctx)` or global `tabs`
  - JSON: direct tab/page definition

## Safety Model

- Scripts run in a sandboxed QuickJS runtime with memory, stack, and timeout limits.
- `launcher.fs` is restricted to the current instance root (cannot access arbitrary system paths).
- JS in `lunaui` is executable content. Treat imported packs/scripts as trusted code.

## Plugin Licensing

LunaLauncher provides the QuickJS runtime and the documented `launcher` interface
to load custom panels. A plugin that is an independent work and only uses this
interface is not automatically under GPL merely because LunaLauncher executes it.
Plugin authors may choose a license for their own work.

Keep plugins independent: use the documented API, do not copy or bundle
LunaLauncher implementation code, and retain notices for any third-party code or
assets you include. Whether a particular plugin is independent can depend on its
implementation and how it is distributed; this guidance is not a legal
determination for every case. The launcher itself and modifications to its GPL
source remain subject to their applicable licenses.

## TypeScript/JSDoc IntelliSense

Use the provided type definitions:

- File: `docs/lunaui/lunaui.d.ts`

In your `lunaui/*.js` script:

```js
/// <reference path="../../docs/lunaui/lunaui.d.ts" />
```

For external editors/workspaces, copy or symlink `lunaui.d.ts` near your scripts.

## Runtime Context

`getTabs(state, ctx)` receives:

- `state`: persisted state from `lunaui/state.json`
- `ctx.languageId`: current launcher language id
- `ctx.instanceRoot`: instance root path
- `ctx.gameRoot`: game directory path

## Global API

Available global object:

- `launcher.setModEnabled(mod, enabled): boolean`
- `launcher.activateVariant(group, option): boolean`
- `launcher.getModState(mod): { found, enabled, fileName, path, ... }`
- `launcher.isModEnabled(mod): boolean | null`
- `launcher.listMods(filter?): LunaManagedMod[]`
- `launcher.getLanguageId(): string`
- `launcher.setState(key, value): boolean`
- `launcher.getState(key): JsonValue | undefined`
- `launcher.saveState(): boolean`
- `launcher.getInstanceSetting(name): JsonValue | undefined`
- `launcher.setInstanceSetting(name, value): boolean`
- `launcher.openFolder(path, create?): boolean`
- `launcher.fs.*`:
  - `exists(path)`
  - `readFile(path)`
  - `writeFile(path, data)`
  - `readdir(path)`
  - `mkdir(path, recursive?)`
  - `rm(path, recursive?)`

## Action Objects

Controls support:

- `setModEnabled`
- `activateVariant`
- `setState`
- `saveState`
- `setInstanceSetting`
- `openFolder`
- `reloadTabs` / `refreshTabs`
- `runHandler` / `callHandler`

`action` can be:

- one object
- array of objects
- string handler name

`openFolder` accepts only paths inside the current instance root. Relative paths are resolved from the instance root. If
`create` is `true`, a missing target directory is created after validating its nearest existing ancestor. The resolved real
path is checked again before opening, so symlink or junction traversal outside the instance is rejected.

## Control Types

Common control `type` values:

- `text` / `label`
- `separator`
- `toggle` / `checkbox`
- `select` / `combo`
- `input` / `lineedit`
- `textarea`
- `number` / `spinbox`
- `accountselect` / `account-select`
- `button`
- `moddetails` (`moddetail` / `modinfo` / `mod-info` aliases)

Controls can use `sourceSetting` to initialize from a registered instance setting. Use the
`setInstanceSetting` action to write the control value back. Unknown/unregistered setting names are rejected.

## `moddetails` Notes

- If `mod` is provided and file exists, launcher parses real mod metadata and renders details like the mod list panel.
- JSON fields (`name`, `description`, `license`, `warning`, etc.) are fallback/augmentation.

## Minimal Example

### Key bindings in Neo UI

Open **Instance Settings → Key Bindings** in Neo UI. Luna bundles the
[keybindings.js](../../launcher/resources/keybindings/keybindings.js) JSRT module.
The panel reads the instance's saved `options.txt` bindings and checks
enabled mod archives for translations and grouping. Click a keyboard or mouse
button to see its assignments. Search by name, action ID, mod group, or key.
To change an assignment, click the action's current key and pick a new one
from the layout or enter it directly, then save. The launcher updates a
single line and checks the file revision before saving.

### Client Settings

```js
/// <reference path="../../docs/lunaui/lunaui.d.ts" />

function getTabs(state, ctx) {
  const enabled = launcher.isModEnabled("ExampleMod.jar") === true;

  return {
    panel: {
      name_i18n: {
        en_US: "Client Settings",
        zh_CN: "客户端设置"
      }
    },
    title: "Example",
    controls: [
      {
        id: "example_mod_enabled",
        type: "toggle",
        label: "Enable ExampleMod",
        default: enabled,
        action: [
          { action: "setModEnabled", mod: "ExampleMod.jar" },
          { action: "saveState" },
          { action: "reloadTabs" }
        ]
      },
      {
        type: "moddetails",
        items: [{ mod: "ExampleMod.jar" }]
      }
    ]
  };
}
```
