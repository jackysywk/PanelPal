# dsh-panel-esp32

DSH Host plugin (no Client half) that drives an **ESP32-S3-BOX-3** status panel
over USB serial and forwards panel button taps as real DSH approval decisions.
It also mirrors a pending `ask_user_question` on the panel (purple QUESTION,
question text and options, paged) while the answer stays in the desktop card.

It replaces an older Python bridge: the panel protocol is unchanged (v2), so the
existing firmware keeps working. The only difference is that the bridge now runs
inside the Harness process and reads the session event feed directly instead of
polling session files.

## Files

| File | Purpose |
| --- | --- |
| `index.js` | Host plugin: `apply(ctx, config)`, serial transport, approval waterfall listener |
| `state.js` | Pure session fold + protocol-v2 payload builder (no DSH imports) |
| `debug.js` | `node debug.js` prints what the plugin would send, with no serial and no DSH |
| `cordis.patch.yml` | Bundle layer: inserts the one Host row |
| `locale/en.json` | Plugin Manager title / description (English) |
| `locale/zh.json` | Traditional Chinese metadata (DSH ships a single `zh` locale for Chinese) |
| `docs/DETAIL.md` | Detail page document: behaviour, wiring, protocol |
| `icon.svg` | 36×36 single-colour icon (panel outline + cat-ear accent) |

## Install

The bundle is installed from its directory, not copied by hand:

```
plugin_manager action: install_bundle, target: <abs path>/panel-plugin
```

`serialport@^12` is declared as a dependency; installation installs it into the
profile. If it is missing or its native binding cannot load, the plugin still
loads: one warning is logged and every approval keeps going to the desktop GUI.

## Configuration (`cordis.patch.yml` row `config`)

| Key | Type | Default | Meaning |
| --- | --- | --- | --- |
| `port` | string | `''` | Serial path; empty auto-detects VID `303A` / PID `1001` (fallback: a single `COM\d+`) |
| `baudRate` | number | `115200` | Port baud rate |
| `enabled` | boolean | `true` | Unregister everything without uninstalling |
| `pauseFile` | string | `<project>\.bridge-pause` (derived from the plugin's own path) | While this file exists the port is closed for `esptool`; empty string disables the gate |
| `panelHoldMs` | number | `30000` | How long the panel keeps an approval before the desktop GUI is asked (a panel tap then never leaves a stale GUI card behind). Shorten it if you want the desktop prompt sooner |
| `debug` | boolean | `false` | Per-frame / per-event debug logging |

Example row override (remember backslashes need quoting in YAML):

```yaml
- id: dsh-panel-esp32
  name: 'dsh-panel-esp32'
  config:
    port: COM6
    baudRate: 115200
    debug: true
```

## Verification without a device

```
.   .\.\tools\test-panel.cmd          # from the project root: all test files
node test/state.test.mjs              # or one file at a time
node debug.js                         # print the frames a scenario would push
```

The tests take no panel and no COM port, so they are safe to run while the plugin
is live:

| File | Covers |
| --- | --- |
| `test/state.test.mjs` | session fold, wire grammar the firmware parses, ordering, focus, eviction, sanitising |
| `test/link.test.mjs` | `@H1\|` line codec: chunked frames, CRLF, junk lines, oversized lines, write failures |
| `test/approval.test.mjs` | the whole approval waterfall: 2 s GUI grace, panel claim, ALLOW/DENY, stale taps, queued requests, OK/`ack` |
| `test/trace.test.mjs` | trace rotation and the `DSH_PANEL_TRACE` override |

`node --test test/` also works outside the DSH sandbox; inside it the runner
cannot fork its per-file workers, which is why the wrapper runs each file
directly.

`debug.js` feeds a canned two-session scenario through the same `state.js` the
plugin uses and prints the exact `@D1|` frames. `index.js` exposes
`__internals` (`SerialLink`, `mount`, `trace`, …) as a seam for those tests; it is
not part of the plugin contract.

## Trace file

Every device frame, approval transition, and port open/close is appended to
`.panel-node.log` next to the project (override: `DSH_PANEL_TRACE`). At 256 KiB
the file is rotated to `.panel-node.log.1`, so one segment of history survives.
`python tools/check-trace.py` folds a trace into a report and flags the usual
failure shapes (silent device, port busy, heartbeat gaps, stale taps, unfinished
approvals).

## Why some decisions were made

- **`prepend: true` on `approval/request`** — the waterfall chain is composed
  with `next()`, so the panel listener must sit outermost for `next()` to reach
  the desktop GUI answerer. Registering last (the default) would mean the GUI
  answers first and the panel could never show buttons.
- **`acts` from tool names** — DSH session events do not record file changes, so
  `acts` counts `tool/call` events whose name is a writing tool (`write`,
  `edit`, `apply_patch`, `str_replace*`, …). Shell tools are not counted.
- **Runtime `schemastery` resolution** — a profile-installed bundle may see the
  scoped or unscoped package name; the schema is resolved with dynamic `import`
  and a `createRequire` fallback, and `Config` stays `undefined` when neither
  resolves (the plugin still works with defensive defaults).
- **`aid` is a panel-local counter** — DSH approval ids are UUIDs; the panel
  protocol expects a small integer, so the plugin issues its own monotonic ids
  and maps returns onto the pending request. Stale taps are dropped.
- **Line limit** — long lines are dropped at 1024 characters (the device only
  sends ASCII, so characters ≈ bytes).
- **Trace rotation, not truncation** — the trace used to be emptied at the cap,
  which threw away the `serial/open` line and the first frames after a flash:
  exactly what the file exists to answer.
