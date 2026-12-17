# VS Code link

The script editor's **VS Code** button opens the script in VS Code, through Linden Lab's extension
(`lindenlab.sl-vscode-plugin`, "Second Life Scripting" in the Marketplace). Saving in VS Code saves and compiles in
Prism, and the compiler's errors show in VS Code on the lines they name. This is the protocol Linden Lab's viewer speaks
(their `doc/external-editor-json-rpc.md`, in the reference viewer at `E:\BoxxyViewer\doc`), so the same extension works
with both viewers unchanged.

## Using it

1. Install VS Code and the Second Life Scripting extension. **Open a folder** in VS Code (the extension does nothing
   without a workspace).
2. Open a script from a prim's Contents tab (Build window) or from inventory, and click **VS Code**.
3. Edit and save in VS Code. Prism shows the new text, saves it and compiles it; errors come back as VS Code
   diagnostics. Saving in Prism writes its text back to VS Code's file.

The extension's own features work on top: `#include` and `#define` for LSL, `require` for Luau, both resolved in the
workspace before the text reaches Prism. A runtime error from the linked script (its `DEBUG_CHANNEL` message) goes to
VS Code too.

One script at a time: the script open in Prism's editor. Closing the editor, or opening another script, ends the link
(VS Code is told to close the file).

## How it works

- `src/local_websocket.h`: a WebSocket server on 127.0.0.1 (and [::1]), port 9020, or `scripting.vscode_port` in the
  preferences. It starts at the first VS Code click, not before, and stays up. Upgrades with an `Origin` header are
  refused (a web page cannot connect).
- `src/script_link.h`: JSON-RPC 2.0, one message per text frame, no batches. On connect, Prism calls
  `session.handshake` with a challenge: the path of a file in `%TEMP%\Prism\scripts` holding a random UUID. The
  extension must send that UUID back, which only a program running as the same user can read. Until it does, only
  `system.*` methods answer.
- The script goes to VS Code as `%TEMP%\Prism\scripts\sl_script_<name>_<md5("<prim>_<item>")>.lsl` (or `.luau`),
  opened with `Code.exe` (found through `code` on the PATH or the usual install folders), else the extension's
  `vscode://` link. Prism checks the file every 250 ms and reads a change once it has stopped changing. Script text
  never crosses the socket.
- `script.compiled` carries the compiler's lines as diagnostics: LSL's `(line, column) : LEVEL : message` from 0 is
  sent from 1, and Luau's `name:line: message` has no column.
- `runtime.error`: debug-channel chat from the linked script's prim, headed `<object> [script:<name>] Script run-time
  error`, with the lines that follow from the same prim within a second.
- `src/script_definitions.h`: the region's script definitions for the extension's Luau tooling. The agent's region's
  `SimulatorFeatures` gives `LSLSyntaxId`; when `%LOCALAPPDATA%\Prism\cache\syntax_<id>` is missing, the
  `ScriptDefinitions` capability's files are written there. Fetched only while the link is up, unlike the reference
  viewer, which fetches them for everyone. A new id is sent as `language.syntax.change`.

Methods: `system.ping`, `system.getVersion`, `system.status`, `system.listMethods`, `language.syntax.id`,
`language.syntax.cache`, `language.syntax.get`, `script.subscribe`, `script.unsubscribe`, `script.list`, and
`object.list` (always empty). The handshake advertises `live_sync`, `compilation`, `syntax_cache` and
`unified_diagnostics`.

## Not done

- The object explorer (Linden Lab's "tight integration": `object.*`, published objects, editing scripts in any object
  from VS Code). The handshake says `commands: false`, and `object.list` is empty.
- `language.syntax` (the keyword lists as JSON); the extension never asks for it.
- Owner-say chat is not forwarded, as in the reference viewer when only live sync is in use.

## Checking it

Offline: start a viewer (`--world-replay fixtures\m3.events`), run the Dev action `vscode_link_listen` (agent control
`dev.run`), then connect a WebSocket client to `ws://127.0.0.1:9020`, answer the handshake with the challenge file's
text, and call the methods.
