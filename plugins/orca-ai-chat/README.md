# Orca AI Chat

Adds a **Chat** tab to the OrcaSlicer main window. You paste an API key,
pick a provider and model, and chat about your slicer settings. The
assistant can read your current settings and objects and suggest changes.
It cannot change anything itself (see CAPABILITIES.md).

Status: written against the published plugin docs for OrcaSlicer 2.5.x.
It has not been run inside Orca. See "Tested and untested" below.

## Requirements

- OrcaSlicer with the Python plugin system (upstream 2.5.x or newer).
  This fork (2.4.0-dev) does not contain the plugin system yet.
- Nothing else. One file, standard library only.

## Install

1. In Orca: File > Plugins > Install local plugin.
2. Pick `orca_ai_chat.py`.
3. Accept the permission prompt (network to your provider, one worker thread).
4. Open the **Chat** tab. If it is hidden, raise
   Preferences > General > Plugins > Visible plugin pages.

## Add a key

1. In the Chat tab click **Settings**.
2. Choose a provider, optionally change the model, paste the key, click **Save**.
3. The key box is cleared. The page never holds the key after saving.

Providers:

- **Anthropic (Messages API)**. Default model `claude-sonnet-5-5`.
- **OpenAI-compatible (chat completions)**. Default `https://api.openai.com/v1`,
  model `gpt-4o-mini`. Set **Base URL** for other services, for example
  `http://localhost:11434/v1` for a local server (no key needed on localhost).

The model name is free text. Check your provider for current names.
`http://` is only accepted for localhost.

## Where the key is stored

Only on this computer. The Settings panel tells you which:

- OS keyring, if the `keyring` Python package is importable (usually not
  inside Orca's Python).
- Otherwise a file `apikey.dat` in this plugin's data folder
  (`orca.host.plugin.storage()`), created with owner-only permissions (0600).
  On Windows, permissions come from your user profile folder.

The key is never written to settings, projects, logs or chat history, is
never shown back in the page, and is redacted from error text. Use
**Delete saved key** to remove it.

## What is sent

With every message the provider receives:

1. Your conversation in this tab.
2. A short instruction text.
3. A JSON snapshot of the sections you left on:
   - Printer: selected preset name and about a dozen keys (nozzle, bed size, flavor, retraction).
   - Filament: preset names and about 20 keys (type, temperatures, fan, flow).
   - Process: preset name and about 30 keys (layer height, walls, infill, supports, speeds).
   - Objects: name, instance count and part count for each object on the plate, and whether the project has unsaved changes.
4. Tool results, if tools are on. The assistant can look up other setting
   names by key. Each lookup shows as a line in the chat.

Click **What is shared** to see this exact text and the destination host.
Turn sections off in Settings.

Never sent: the API key, files, G-code, model geometry, project files, or
any setting whose name looks like a credential or printer login
(`password`, `apikey`, `access_code`, `token`, `printhost`, `user`, and so on).
Custom G-code blocks are not listed in key searches.

Your provider's own data policy applies to what is sent.

## Use

- Enter sends. Shift+Enter adds a line.
- **Stop** cancels the reply. **Clear** resets the conversation.
- When the assistant wants a change it shows a card with the setting,
  current value, proposed value and reason. Apply it yourself in Orca's
  settings panel. **Copy** puts `key = value` on the clipboard.

Errors say what to fix: bad key, missing key, rate limit, no network,
blocked by Orca's permission prompt, unknown model.

## Known limits

- Read-only. Orca's plugin API has no way to write settings, select
  objects, switch tabs or slice. The assistant proposes, you apply.
- Orca asks permission for file creation each time a new file is created
  (the settings and key files, first save only).
- If you decline a network prompt, chat fails with a "blocked by Orca" message.
  Custom base URLs trigger their own prompt on first use.
- Whether Orca's embedded Python ships `ssl` is not documented. If it
  does not, https calls fail and the tab shows a warning in Settings.
  There is no workaround inside a single file; it needs a bundled wheel or a Python build with ssl.
- Object names and some object fields are read through attributes the docs
  do not list. If they are missing, only counts are shared.
- Streaming reaches the page by polling every 150 ms.
- History sent is capped to the last 40 messages.
- Plugins are not sandboxed. Read the source before you install it.

## Tested and untested

Tested with pytest and a mocked `orca` module (55 tests): provider request
and stream parsing for both APIs, error mapping, context builder, section
toggles and credential filtering, tool dispatch, write confirmation gate,
key and settings storage, the chat loop, and the page script (rendered in
headless Chromium with a mocked bridge).

Not tested inside real Orca: plugin loading, the exact `orca.host` call
names and return types, the Pages bridge, audit-hook permission strings,
worker thread behaviour, the page in Orca's embedded browser, `ssl`
availability. These are listed in CAPABILITIES.md.

Run the tests: `pip install pytest && pytest` in this folder.

## Files

- `orca_ai_chat.py`: the plugin
- `CAPABILITIES.md`: what the Orca plugin API allows and does not
- `tests/`: unit tests
