#!/usr/bin/env node
/**
 * Offline preview for `dsh-panel-esp32`: prints the protocol-v2 frames the
 * plugin would push for a canned scenario. No DSH, no serialport, no device.
 *
 *   node debug.js
 *
 * `state.js` is the same pure module the Host plugin folds events with, so the
 * output here is exactly what the panel would receive (minus the real clock).
 */

import { SessionTracker, buildPanelState } from './state.js'

/** Fixed clock so the output is stable and diffable. */
let clock = Date.UTC(2026, 0, 1, 0, 0, 0)
const tracker = new SessionTracker({ now: () => clock })

const main = { id: 's-main', header: { cwd: 'C:\\Users\\jacky\\OneDrive\\桌面\\Project\\ESP-32' } }
const side = { id: 's-side', header: { cwd: '/home/jacky/work/web-app' } }
const hostile = { id: 's-hostile', header: { cwd: '/tmp/w|c"d\\x' } }

const feed = (session, type, data = {}) => tracker.onEvent(session, { type, data })

let seq = 0
const frame = (label, aid = 0, focusedId = null) => {
  seq += 1
  const payload = buildPanelState({
    sessions: tracker.sessions,
    now: clock,
    seq,
    aid,
    focusedId,
  })
  console.log('# ' + label)
  console.log('@D1|' + JSON.stringify(payload))
  console.log('')
}

// 1. One session running a turn for 37 s with two tool calls.
feed(main, 'turn/start', { turn: 1 })
clock += 37000
feed(main, 'tool/call', { turn: 1, step: 1, name: 'pwsh', arguments: '{}' })
feed(main, 'tool/call', { turn: 1, step: 1, name: 'apply_patch', arguments: '{}' })
frame('turn running: 37 s, 2 tool calls, 1 file change')

// 2. A second session parks on an approval and becomes the focus.
feed(side, 'turn/start', { turn: 1 })
feed(side, 'tool/call', { turn: 1, step: 1, name: 'run_code', arguments: '{}' })
feed(side, 'approval/asked', { id: 'apr-1', toolName: 'run_code' })
frame('approval shown on the panel (aid=7), approval session focused', 7, 's-side')

// 3. The panel tap resolves it; the session returns to working.
clock += 9000
feed(side, 'approval/decided', { id: 'apr-1', outcome: 'allowed-once' })
frame('after the panel allowed it: aid=0, side session back to working')

// 4. Both turns end: elapsed freezes, one done and one error.
clock += 4000
feed(main, 'turn/end', { turn: 1, reason: { kind: 'completed' } })
feed(side, 'turn/end', { turn: 1, reason: { kind: 'error', error: { message: 'boom', code: 'E_TEST' } } })
frame('both turns ended (main done, side error), elapsed frozen')

// 5. A hostile cwd/tool name proves the sanitiser: no `|`, `"` or `\` survives.
feed(hostile, 'turn/start', { turn: 1 })
feed(hostile, 'tool/call', { turn: 1, name: 'write|evil"name\\x', arguments: '{}' })
frame('hostile path/tool name sanitised before it reaches the wire')

console.log('# done: ' + String(seq) + ' frames, ' + String(tracker.sessions.size) + ' tracked sessions')
