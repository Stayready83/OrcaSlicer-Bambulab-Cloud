# Orca plugin API: what was allowed and what was not

Source: orcaslicer.com plugin docs (v2.5.4), read on 2026-12-19. One page
(plugin_development) was only partly readable; its second half (C++ plugin
type guide) was not read. "Unverified" means not stated in the docs read.

Doc pages used:

- https://www.orcaslicer.com/wiki/developer_reference/plugin_development/plugin_development.html
- https://www.orcaslicer.com/wiki/developer_reference/plugin_development/plugin_system.html
- https://www.orcaslicer.com/wiki/plugins/plugins_types.html
- https://www.orcaslicer.com/wiki/developer_reference/plugin_development/api_reference/registry.html
- https://www.orcaslicer.com/wiki/developer_reference/plugin_development/api_reference/host.html
- https://www.orcaslicer.com/wiki/developer_reference/plugin_development/api_reference/host_ui.html
- https://www.orcaslicer.com/wiki/developer_reference/plugin_development/api_reference/pages.html
- https://www.orcaslicer.com/wiki/developer_reference/plugin_development/plugin_audit_hook.html

## Answers to the three questions

### 1. Can a Pages plugin read print/process/filament/printer settings?

Yes, read only, through `orca.host`:

- `orca.host.preset_bundle()` returns the live preset bundle with
  collections `prints`, `printers`, `filaments`.
- Collections: `selected_preset()`, `selected_preset_name()`, `edited_preset()`,
  `preset_names()`, `find_preset(name)`.
- Current presets: `current_process_preset()`, `current_printer_preset()`,
  `current_filament_preset_names()`.
- Live full config: `full_config_keys()`, `full_config_value(key)`.
- Preset: `config_keys()`, `config_value(key)`, `is_dirty`.
- Also `orca.host.model()` (objects, volumes, instances, mesh read-only),
  `orca.host.plater()` (`is_project_dirty()`), `orca.host.app_language()`.

Unverified: which object owns each method (bundle or `orca.host`; the plugin
tries the bundle first, then host), the return type of `full_config_value`
(plugin accepts any), and attribute names such as `ModelObject.name`
(read with `getattr`, skipped if absent).

### 2. Can a plugin write settings, select objects, switch tabs, slice?

No. Not documented, and the host page says it exposes no such calls.

- Settings: no create/edit/import/export of presets, no value setter.
- Select objects, switch tabs, slice, drive the main UI: no API listed.
- Only state-changing call found: `orca.host.preset.bundles.reload_local(bundle_id)`
  (re-reads local bundles; does not edit values). Not used.
- Slicing Pipeline plugins are described as able to "inspect or modify the
  live slicing graph" and edit exported G-code. The docs do not show a
  modify path and it is not a settings editor. Not used.
- Plugin-owned UI exists: `orca.host.ui.message`, `show_dialog`,
  `create_window`, `create_dock_panel`, `push_notification`. These are the
  plugin's own windows, not control of Orca's.

Result: "control the screen" is not possible from the plugin API. The chat
instead exposes `propose_change`, which shows a card (setting, current
value, proposed value, reason, Copy button). The user applies it by hand.

The code already contains the write path so a future API needs no redesign:
`WriteBackend` (interface), `ToolRegistry._propose` (asks the user through
a confirm card before calling `backend.apply`), and tests for accept and
decline. The shipped backend is `NullWriteBackend` (cannot write).

### 3. Network calls from a Pages plugin

- No plugin network API. Plugins use stdlib networking (`urllib`, `http.client`, `socket`).
- An audit hook gates it. Events: `http.client.connect/send`, `urllib.Request`
  (target = URL), `socket.connect/getaddrinfo/...` (target = address tuple string).
- First use of a target prompts Yes/No; Yes is saved per plugin by exact string;
  No raises `PermissionError`. No wildcard or allowed-host list.
- `orca.request_permissions(network_http=[...], network_socket=[...], threading=True, ...)`
  may be called in `register_capabilities()` to ask once at install. The
  plugin pre-declares the two default provider endpoints and its worker thread.
  Exact string formats are guesses; if they do not match, Orca prompts on first use.
- Thread starts are audited (`threading` permission). The plugin falls back
  to running inline (blocks the UI) if a thread cannot start.
- **Unverified:** whether the embedded Python has `ssl`/`urllib` usable.
  No page says. The docs show wheel dependencies installed with a bundled
  `uv`, so a wheel is possible, but this plugin declares none. If `ssl` is
  missing the plugin shows a warning and https calls fail.
- File creation always prompts and is not persisted. Paths with "secret",
  "cert" or "conf" in the name are blocked, so the key file is `apikey.dat`.
- This is a permission system, not a sandbox.

## API calls this plugin makes

| Call | Status |
| --- | --- |
| `# /// script` block with `[tool.orcaslicer.plugin]` | documented |
| `@orca.plugin`, `orca.base`, `register_capabilities()`, `orca.register_capability` | documented (instance-method form assumed) |
| `orca.pages.PagesPluginCapabilityBase`: `get_name`, `get_ui`, `on_message`, `post_message` | documented |
| JS `orca.postMessage`, `orca.onMessage` | documented |
| `--orca-bg`, `--orca-fg`, `--orca-accent` CSS variables | documented ("etc." not listed, page falls back to light colors) |
| `orca.request_permissions(...)` | documented, keyword names as in docs |
| `orca.host.plugin.storage()` | documented |
| `orca.host.preset_bundle()`, `full_config_keys/value`, `selected_preset_name`, `current_filament_preset_names` | documented, owner of each unverified |
| `orca.host.model().objects()`, `.instances()`, `.volumes()` | documented |
| `ModelObject.name` | unverified |
| `orca.host.plater().is_project_dirty()` | documented |
| Calling `post_message` from a worker thread | avoided: worker queues events and the page polls, so `post_message` is only called from `on_message` |
| Using the Config tab / JSON capability config for the key | not used (in-page Settings instead; saving the key through `save_config` was avoided because it is stored in `config.json` in the clear) |

## Smallest C++ changes for real screen control

First: **this fork (version.inc `2.4.0-dev`) has no plugin host at all.** A search of
`src/`, `deps/`, `deps_src/` for pybind, `Python.h`, `orca_plugins` finds
nothing. The plugin system is in upstream OrcaSlicer 2.5.x. Step 0 is to
merge or port that system into this fork. Without it this plugin cannot run here.

After that, the write calls would go in the same Python binding module that
defines `orca.host` (file name not checked; look where `preset_bundle` is
bound). Suggested additions, all main-thread, each guarded by a new
audit-hook permission category (for example `UiControl`) that always prompts:

1. `orca.host.ui_control.set_option(preset_type, key, value_str)`.
   Route to the live tab: find the `Tab` for the preset type and call
   `Tab::load_key_value(opt_key, value)` then `Tab::update_dirty()`
   (`src/slic3r/GUI/Tab.hpp:434`, `:376`). That keeps the dirty mark, undo
   and UI in sync, unlike editing `PresetBundle` directly.
2. `orca.host.ui_control.select_tab(name)`: wrap `MainFrame::select_tab`
   (`MainFrame.hpp:329`).
3. `orca.host.ui_control.select_all()` / `clear_selection()` and object
   select by index: wrap `Plater::select_all` (`Plater.hpp:453`) and
   `Selection::remove_all` (`Selection.hpp:242`).
4. `orca.host.ui_control.reslice()`: wrap `Plater::reslice` (`Plater.hpp:505`).
5. Python side: have the plugin set a `WriteBackend` that calls (1). The
   confirmation card in the chat already gates it.

Items 1 and 4 are enough for "change a setting and re-slice". Function
names above were checked in this fork's headers; the binding layer was not,
because it is absent.
