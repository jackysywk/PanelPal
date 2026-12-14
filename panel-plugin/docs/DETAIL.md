# ESP32 status panel

A physical status panel for the desktop Harness: an **ESP32-S3-BOX-3** on USB
serial shows what the live sessions are doing, and its **APPROVE / DENY**
buttons answer real approval requests.

## What it does

- Reads `session/event` and folds at most 8 sessions into one compact record
  each: project (last path segment of the session cwd), state
  (`idle` / `working` / `approval` / `question` / `done` / `error`), seconds in
  the current turn, tool calls, and changed files.
- Pushes protocol **v2** state frames to the panel: `@D1|<json>\n`, one line per
  push, immediately when the derived state changes and as a 1 s heartbeat,
  throttled to well under 20 frames/s.
- Focused session = the one with a pending approval, else the one waiting on an
  `ask_user_question`, else the most recently active one. Pushed list sorted
  approval → question → working → done → error → idle, most recent first, at
  most 4 entries (`s0`..`s3`).
- `ask_user_question` tool calls park their session in `question` and carry the
  question text in `q` (UTF-8: prompt, header and every option label, up to 600
  characters). The panel shows it as a purple QUESTION screen with a sound cue;
  answering still happens in the PC question card, so the plugin never touches
  the `user-questions/request` waterfall.
- Registers a **prepended** `approval/request` waterfall listener and gives the
  panel the request first. DSH cannot retract a desktop prompt once it is shown,
  so the GUI is only started when the panel gives the request back: after
  `panelHoldMs` without a tap (default 30 s) the buttons are withdrawn and
  `next()` runs; with no panel attached (no port, cable out) the GUI is asked
  immediately. A panel tap therefore never leaves a stale desktop card behind.
  The panel shows exactly one approval at a time; further requests take a ticket
  in arrival order (up to 4) and reach the panel as the previous one finishes.
- Reads `@H1|` device events: `act` resolves the pending approval (a tap whose
  `aid` no longer matches is dropped), `ack` clears the DONE / ERROR of the row
  the user is looking at (`i`), `mute` is remembered only, `nav` and the debug
  events are ignored.
- Closes the port while the pause file exists (`pauseFile`) so `esptool` can
  claim COM6 during flashing, and reopens by itself afterwards.
- Appends every device frame, approval transition, and port event to
  `.panel-node.log` in the project root (`DSH_PANEL_TRACE` overrides the path;
  rotated to `.1` at 256 KiB), so a panel problem can be diagnosed without a
  debugger.

## What plugs in where

| Direction | DSH extension point | Notes |
| --- | --- | --- |
| Session activity in | `ctx.on('session/event', (session, event) => …)` | post-commit feed; no polling of session files |
| Session removal | `ctx.on('api-session/removed', id => …)` | drops cached records |
| Decisions out | `ctx.on('approval/request', handler, { prepend: true })` | waterfall; `next()` reaches the desktop GUI first |
| Lifecycle | `ctx.effect(...)` for the serial link, heartbeat, listeners, and dispose | reload leaves no open port, timer, or listener |

The serial link is optional. `serialport` is resolved with a dynamic `import()`
inside `try/catch`, then `createRequire`; if neither works the plugin stays
loaded, logs one warning, and every approval goes to the GUI.

## Protocol it speaks

Push (plugin → panel), one line:

```
@D1|{"v":2,"seq":12,"st":"working","proj":"ESP-32","tool":"pwsh","el":37,"tc":7,"acts":0,
     "n":2,"f":0,"aid":0,"s0":"w|ESP-32|pwsh|37|7|0","s1":"a|web-app|run_code|133|2|0"}
```

- `v` protocol version (2), `seq` monotonic frame counter starting at 1.
- `st` focused session state, `proj` / `tool` / `el` / `tc` / `acts` its fields.
- `n` pushed session count (≤ 4), `f` focus index inside the pushed list.
- `s0..s3`: `<letter>|<proj>|<tool>|<el>|<tc>|<acts>` with letter
  `i` / `w` / `a` / `q` / `d` / `e`.
- `aid` current panel approval id (`0` when none).
- `ask` what the pending approval would do, e.g. `pwsh: pio run -t upload`. The
  plugin pairs the request with the `tool/call` it belongs to (same `callId`) and
  summarises the most telling argument, falling back to `reason`,
  `displayReason.en`, then the tool name. Up to 200 ASCII characters: the panel
  shows two 25-column lines beside the mascot and pages the rest in four
  full-width lines (tap the text). Empty while nothing is pending.
- `q` / `qi`: the pending question text and the pushed-row index it belongs to
  (`-1` when none). The text keeps UTF-8 and newlines; double quotes, `|` and
  backslashes become spaces so the firmware's tiny JSON reader only has to
  decode `\n`. The panel pages it four lines at a time beside (then without)
  the mascot.
- Every other string is stripped to printable ASCII (32..126), whitespace is
  collapsed, `|`, `"` and `\` become spaces, `proj` / `tool` are truncated to 16
  characters.

Device events (panel → plugin), one line: `@H1|<json>`, for example
`{"ev":"act","a":"allow","aid":3}` or `{"ev":"mute","muted":true}`. Every other
line is ignored: `@L1|` device logs and un-prefixed debug output.

## Limitations

- `acts` counts tool calls whose name is a file-writing tool (`write`, `edit`,
  `apply_patch`, `str_replace*`, …). Shell tools are not counted, because DSH
  session events do not record file changes directly.
- The USB CDC device reports vendor `303A` / product `1001`; auto-detect also
  accepts a single `COM\d+` port as a fallback. Any other device needs an
  explicit `port`.
- A fifth simultaneous request skips the panel queue and goes straight to the
  GUI, so the panel can never build an unbounded backlog.
- The GUI prompt is not retracted when the panel takes over; both may be
  visible, and the first answer wins.
