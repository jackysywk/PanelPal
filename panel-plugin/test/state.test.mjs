/**
 * Unit tests for the pure half of the plugin: the session fold and the protocol
 * v2 payload. These need no Host and no hardware.
 */

import test from 'node:test'
import assert from 'node:assert/strict'

import {
  MAX_FIELD_CHARS,
  MAX_PUSHED_SESSIONS,
  MAX_QUESTION_CHARS,
  PROTOCOL_VERSION,
  STATE_LETTER,
  SessionTracker,
  buildPanelState,
  describeApproval,
  elapsedSeconds,
  formatQuestion,
  isFileChangeTool,
  orderedSessions,
  projectName,
  sanitizeQuestion,
  sanitizeText,
  summarizeToolCall,
} from '../state.js'

/** Tracker with a hand-driven clock, so elapsed times are exact. */
function clockTracker() {
  let now = 1_000_000
  const tracker = new SessionTracker({ now: () => now, maxTracked: 8 })
  return {
    tracker,
    advance(seconds) {
      now += seconds * 1000
      return now
    },
    /** Current fake epoch milliseconds (a function, so it never goes stale). */
    read() {
      return now
    },
  }
}

function turn(tracker, id, type, data = {}, cwd = 'C:\\work\\demo') {
  return tracker.onEvent({ id, header: { cwd } }, { type, data })
}

test('sanitizeText keeps only printable ASCII and strips separators', () => {
  assert.equal(sanitizeText('ESP-32'), 'ESP-32')
  assert.equal(sanitizeText('a|b"c\\d'), 'a b c d')
  assert.equal(sanitizeText('  two   spaces  '), 'two spaces')
  assert.equal(sanitizeText('tab\there\nnewline'), 'tab here newline')
  assert.equal(sanitizeText('工作階段'), '')
  assert.equal(sanitizeText(null), '')
  assert.equal(sanitizeText(undefined), '')
  assert.equal(sanitizeText('x'.repeat(40)).length, MAX_FIELD_CHARS)
  assert.equal(sanitizeText('abcdefghij', 4), 'abcd')
})

test('sanitizeQuestion keeps CJK and newlines for the panel question screen', () => {
  assert.equal(sanitizeQuestion('市場範圍: 港股？'), '市場範圍: 港股？')
  assert.equal(sanitizeQuestion('a\r\nb\t c'), 'a\nb c')
  assert.equal(sanitizeQuestion('say "hi" | x\\y'), 'say hi x y')
  assert.equal(sanitizeQuestion('  工作\n\n\n階段  '), '工作\n\n階段')
  assert.equal(sanitizeQuestion('你'.repeat(700)).length, MAX_QUESTION_CHARS)
  assert.equal(sanitizeQuestion('x'.repeat(700)).length, MAX_QUESTION_CHARS)
  assert.equal(sanitizeQuestion(null), '')
  assert.equal(sanitizeQuestion(undefined), '')
})

test('formatQuestion turns ask_user_question arguments into panel text', () => {
  const two = JSON.stringify({
    questions: [
      {
        id: 'market',
        header: '市場範圍',
        question: '你想分析今日（2026-12-14）哪個股市？',
        multi_select: true,
        options: [
          { label: '港股（恒指/科指）', description: '收市已於 16:00 完成' },
          { label: '台股（加權指數）' },
        ],
      },
      {
        id: 'focus',
        header: '分析重點',
        question: '希望重點看什麼？',
        options: [{ label: '大盤指數與資金面' }],
      },
    ],
  })
  assert.equal(
    formatQuestion(two),
    '1/2 市場範圍: 你想分析今日（2026-12-14）哪個股市？\n'
    + '- 港股（恒指/科指）\n'
    + '- 台股（加權指數）\n'
    + '2/2 分析重點: 希望重點看什麼？\n'
    + '- 大盤指數與資金面')
  assert.equal(
    formatQuestion('{"questions":[{"question":"Continue?","options":[{"label":"Yes"},{"label":"No"}]}]}'),
    'Continue?\n- Yes\n- No')
  assert.equal(formatQuestion({ questions: [{ question: 'Bare object', options: [] }] }), 'Bare object')
  assert.equal(formatQuestion('{"questions":[]}'), '')
  assert.equal(formatQuestion('{not json'), '')
  assert.equal(formatQuestion(null), '')
})

test('projectName takes the last path segment of either separator', () => {
  assert.equal(projectName('C:\\Users\\jacky\\OneDrive\\桌面\\Project\\ESP-32'), 'ESP-32')
  assert.equal(projectName('/home/jacky/esp32'), 'esp32')
  assert.equal(projectName(''), '')
  assert.equal(projectName(undefined), '')
})

test('isFileChangeTool only counts tools that write', () => {
  for (const name of ['write', 'edit', 'apply_patch', 'str_replace_editor', 'notebook_edit']) {
    assert.ok(isFileChangeTool(name), name)
  }
  for (const name of ['', 'pwsh', 'read', 'grep', 'web_search', 'todo_write']) {
    assert.equal(isFileChangeTool(name), false, name)
  }
})

test('a full turn folds into done with a frozen elapsed time', () => {
  const clock = clockTracker()
  const { tracker, advance } = clock
  turn(tracker, 's1', 'turn/start')
  advance(37)
  turn(tracker, 's1', 'tool/call', { name: 'pwsh' })
  turn(tracker, 's1', 'tool/result', {})
  turn(tracker, 's1', 'tool/call', { name: 'apply_patch' })
  turn(tracker, 's1', 'tool/result', {})

  const live = tracker.sessions.get('s1')
  assert.equal(live.st, 'working')
  assert.equal(live.tc, 2)
  assert.equal(live.acts, 1, 'only apply_patch changes files')
  assert.equal(elapsedSeconds(live, clock.read()), 37)

  advance(5)
  turn(tracker, 's1', 'turn/end', { reason: { kind: 'completed' } })
  const done = tracker.sessions.get('s1')
  assert.equal(done.st, 'done')
  assert.equal(done.t0, 0)
  assert.equal(elapsedSeconds(done, clock.read()), 42, 'elapsed keeps running until turn/end')
  advance(600)
  assert.equal(elapsedSeconds(done, clock.read()), 42, 'and then freezes')
})

test('a failed turn ends in error, not done', () => {
  const { tracker } = clockTracker()
  turn(tracker, 's2', 'turn/start')
  turn(tracker, 's2', 'turn/end', { reason: { kind: 'failed' } })
  assert.equal(tracker.sessions.get('s2').st, 'error')
})

test('approval/asked parks the session and approval/decided releases it', () => {
  const { tracker } = clockTracker()
  turn(tracker, 's1', 'turn/start')
  turn(tracker, 's1', 'approval/asked', { id: 7, toolName: 'run_code' })
  const asked = tracker.sessions.get('s1')
  assert.equal(asked.st, 'approval')
  assert.equal(asked.approvalId, '7')
  assert.equal(asked.tool, 'run_code')

  turn(tracker, 's1', 'tool/call', { name: 'read' })
  assert.equal(tracker.sessions.get('s1').st, 'approval', 'a tool call must not clear approval')

  turn(tracker, 's1', 'approval/decided', { outcome: 'allowed-once' })
  const decided = tracker.sessions.get('s1')
  assert.equal(decided.approvalId, '')
  assert.equal(decided.st, 'working', 'the turn is still open')

  turn(tracker, 's1', 'turn/end', { reason: { kind: 'completed' } })
  turn(tracker, 's1', 'approval/asked', { id: 8 })
  turn(tracker, 's1', 'approval/decided', {})
  assert.equal(tracker.sessions.get('s1').st, 'idle', 'no open turn -> idle after a decision')
})

test('acknowledge clears a finished turn only', () => {
  const { tracker } = clockTracker()
  turn(tracker, 's1', 'turn/start')
  assert.equal(tracker.acknowledge('s1'), false, 'a working turn is not acknowledged')
  turn(tracker, 's1', 'turn/end', { reason: { kind: 'completed' } })
  assert.equal(tracker.acknowledge('s1'), true)
  assert.equal(tracker.sessions.get('s1').st, 'idle')
  assert.equal(tracker.acknowledge('s1'), false, 'acknowledging twice is a no-op')
  assert.equal(tracker.acknowledge('missing'), false)
})

test('onEvent and onRemoved never throw on junk input', () => {
  const { tracker } = clockTracker()
  assert.doesNotThrow(() => tracker.onEvent(null, null))
  assert.doesNotThrow(() => tracker.onEvent({ id: 42 }, { type: 'turn/start' }))
  assert.doesNotThrow(() => tracker.onEvent({ id: 's1' }, { type: 'nonsense/type' }))
  assert.doesNotThrow(() => tracker.onRemoved(undefined))
  assert.doesNotThrow(() => tracker.onRemoved('nope'))
})

test('tracking is capped and never evicts a session holding an approval', () => {
  const { tracker } = clockTracker()
  turn(tracker, 'approval-holder', 'approval/asked', { id: 1 })
  for (let i = 0; i < 12; i += 1) {
    turn(tracker, 's' + String(i), 'turn/start')
  }
  assert.ok(tracker.sessions.size <= 8, 'cap is enforced')
  assert.ok(tracker.sessions.has('approval-holder'), 'the approval holder survives eviction')
  assert.ok(tracker.sessions.has('s11'), 'newest sessions survive')
})

test('buildPanelState orders by priority, then by recency', () => {
  const clock = clockTracker()
  const { tracker, advance } = clock
  turn(tracker, 'idle-one', 'turn/start')
  turn(tracker, 'idle-one', 'turn/end', { reason: { kind: 'completed' } })
  advance(1)
  turn(tracker, 'working-one', 'turn/start')
  advance(1)
  turn(tracker, 'approval-one', 'turn/start')
  turn(tracker, 'approval-one', 'approval/asked', { id: 3, toolName: 'run_code' })
  advance(1)
  turn(tracker, 'error-one', 'turn/start')
  turn(tracker, 'error-one', 'turn/end', { reason: { kind: 'failed' } })

  const payload = buildPanelState({ sessions: tracker.sessions, now: clock.read(), seq: 5 })
  assert.equal(payload.v, PROTOCOL_VERSION)
  assert.equal(payload.seq, 5)
  assert.equal(payload.n, 4)
  assert.equal(payload.st, 'approval', 'approval sorts first')
  assert.equal(payload.f, 0)
  assert.equal(payload.proj, 'demo')
  assert.equal(payload.tool, 'run_code')
  assert.equal(payload.aid, 0, 'the transport, not the fold, owns aid')

  const letters = [0, 1, 2, 3].map((i) => payload['s' + String(i)][0])
  assert.deepEqual(letters, ['a', 'w', 'd', 'e'])
})

test('one session record matches the wire grammar the firmware parses', () => {
  const clock = clockTracker()
  const { tracker, advance } = clock
  turn(tracker, 's1', 'turn/start', {}, 'C:\\work\\my|weird"proj')
  advance(9)
  turn(tracker, 's1', 'tool/call', { name: 'apply_patch' })
  turn(tracker, 's1', 'tool/result', {})
  const payload = buildPanelState({ sessions: tracker.sessions, now: clock.read(), seq: 1 })
  const record = payload.s0

  assert.equal(typeof record, 'string')
  const fields = record.split('|')
  assert.equal(fields.length, 6, 'st|proj|tool|el|tc|acts')
  assert.ok(Object.values(STATE_LETTER).includes(fields[0]), 'single-letter state')
  assert.ok(fields[1].length <= MAX_FIELD_CHARS)
  assert.ok(fields[2].length <= MAX_FIELD_CHARS)
  for (const index of [3, 4, 5]) {
    assert.match(fields[index], /^\d+$/, 'numbers are decimal integers')
    assert.ok(Number(fields[index]) < 2 ** 31, 'fits the firmware int32 read')
  }
  assert.ok(record.length < 120, 'fits the firmware parse_session buffer')
  assert.equal(fields[3], '9')
  assert.equal(fields[4], '1')
  assert.equal(fields[5], '1')
  assert.equal(fields[1], 'my weird proj', 'separators are neutralised')
})

test('focus falls back to the asking session, then to the most recent one', () => {
  const { tracker, advance } = clockTracker()
  turn(tracker, 'older', 'turn/start', {}, 'C:\\work\\alpha')
  advance(1)
  turn(tracker, 'newer', 'turn/start', {}, 'C:\\work\\beta')
  turn(tracker, 'newer', 'turn/end', { reason: { kind: 'failed' } })
  advance(1)
  turn(tracker, 'asking', 'turn/start', {}, 'C:\\work\\gamma')
  turn(tracker, 'asking', 'approval/asked', { id: 11 })

  const asking = buildPanelState({ sessions: tracker.sessions })
  assert.equal(asking.st, 'approval')
  assert.equal(asking.proj, 'gamma')
  assert.equal(asking.s0[0], 'a')

  turn(tracker, 'asking', 'approval/decided', {})
  const recent = buildPanelState({ sessions: tracker.sessions })
  assert.equal(recent.st, 'working', 'the asking turn is still open')
  assert.equal(recent.proj, 'gamma', 'and it is still the most recent session')

  const pinned = buildPanelState({ sessions: tracker.sessions, focusedId: 'older' })
  assert.equal(pinned.proj, 'alpha')
  assert.equal(pinned.st, 'working', 'an explicit focus wins')
  assert.equal(pinned['s' + String(pinned.f)].split('|')[1], 'alpha', 'f points at the focused row')
})

test('more sessions than the panel can show keeps the focused one visible', () => {
  const { tracker, advance } = clockTracker()
  for (let i = 0; i < 6; i += 1) {
    turn(tracker, 's' + String(i), 'turn/start')
    advance(1)
  }
  const payload = buildPanelState({ sessions: tracker.sessions, focusedId: 's0' })
  assert.equal(payload.n, MAX_PUSHED_SESSIONS)
  assert.ok(payload.f >= 0 && payload.f < payload.n)
  const focusedRecord = payload['s' + String(payload.f)]
  assert.ok(focusedRecord.includes('demo'))
  assert.equal(payload.st, 'working')
})

test('an empty tracker still produces a valid v2 frame', () => {
  const payload = buildPanelState({ sessions: new Map() })
  assert.equal(payload.n, 0)
  assert.equal(payload.f, 0)
  assert.equal(payload.st, 'idle')
  assert.equal(payload.aid, 0)
  assert.equal(payload.seq, 1)
  assert.equal(payload.s0, undefined)
})

test('aid and seq are clamped to the values the firmware can read', () => {
  const payload = buildPanelState({ sessions: new Map(), aid: -3, seq: 0 })
  assert.equal(payload.aid, 0)
  assert.equal(payload.seq, 1)
  const high = buildPanelState({ sessions: new Map(), aid: 65535, seq: 12.9 })
  assert.equal(high.aid, 65535)
  assert.equal(high.seq, 12)
})

test('orderedSessions is exactly the row order the payload publishes', () => {
  const clock = clockTracker()
  const { tracker, advance } = clock
  turn(tracker, 'a-idle', 'turn/start')
  turn(tracker, 'a-idle', 'turn/end', { reason: { kind: 'completed' } })
  advance(1)
  turn(tracker, 'b-working', 'turn/start')
  advance(1)
  turn(tracker, 'c-asking', 'turn/start')
  turn(tracker, 'c-asking', 'approval/asked', { id: 5 })

  const { pushed, focused } = orderedSessions(tracker.sessions, null)
  const payload = buildPanelState({ sessions: tracker.sessions, now: clock.read() })
  assert.equal(pushed.length, payload.n)
  assert.equal(focused, pushed[payload.f])
  pushed.forEach((record, index) => {
    const row = payload['s' + String(index)]
    assert.equal(row, STATE_LETTER[record.st] + '|' + row.slice(2),
      'row ' + String(index) + ' belongs to ' + record.id)
  })
  assert.deepEqual(pushed.map((record) => record.id), ['c-asking', 'b-working', 'a-idle'])
})

test('a tool call is summarised by the argument that says what it does', () => {
  assert.equal(
    summarizeToolCall({ name: 'pwsh', arguments: '{"command":"pio run -t upload"}' }),
    'pwsh: pio run -t upload')
  assert.equal(
    summarizeToolCall({ name: 'apply_patch', arguments: { file_path: 'src/ui.c' } }),
    'apply_patch: src/ui.c')
  assert.equal(
    summarizeToolCall({ name: 'read', arguments: '{"path":"README.md","limit":5}' }),
    'read: README.md')
  assert.equal(summarizeToolCall({ name: 'run', arguments: '{"timeoutMs":5}' }), 'run',
    'no informative argument leaves just the tool name')
  assert.equal(summarizeToolCall({ name: 'pwsh', arguments: 'Get-Date -Format o' }),
    'pwsh: Get-Date -Format o', 'a bare command string is still shown')
  assert.equal(summarizeToolCall({ name: 'x', arguments: 'line one\nline two' }), 'x: line one',
    'only the first line goes to a 26-column screen')
  assert.equal(summarizeToolCall(null), '')
})

test('describeApproval prefers what would run over a generic reason', () => {
  const call = { name: 'pwsh', arguments: '{"command":"pio run -t upload"}' }
  assert.equal(describeApproval({ toolName: 'pwsh', reason: 'needs escalation' }, call),
    'pwsh: pio run -t upload')
  assert.equal(describeApproval({ toolName: 'pwsh', reason: 'needs escalation' }), 'needs escalation',
    'no remembered call falls back to the request reason')
  assert.equal(describeApproval({ toolName: 'pwsh', displayReason: { en: 'Run a command', zh: '執行指令' } }),
    'Run a command')
  assert.equal(describeApproval({ toolName: 'pwsh' }), 'pwsh')
  assert.equal(describeApproval(null), '')
})

test('the ask field reaches the wire sanitised and bounded', () => {
  const payload = buildPanelState({ sessions: new Map(), ask: 'pwsh: pio|run "x\\y"' })
  assert.equal(payload.ask, 'pwsh: pio run  x y')
  assert.equal(buildPanelState({ sessions: new Map(), ask: 'a'.repeat(400) }).ask.length, 200)
  assert.equal(buildPanelState({ sessions: new Map(), ask: '工作' }).ask, '', 'no CJK reaches an ASCII screen')
  assert.equal(buildPanelState({ sessions: new Map() }).ask, '')
})

test('a tool call is remembered by callId for the matching approval', () => {
  const clock = clockTracker()
  const { tracker } = clock
  turn(tracker, 's1', 'turn/start')
  turn(tracker, 's1', 'tool/call', { callId: 'c1', name: 'pwsh', arguments: '{"command":"dir"}' })
  turn(tracker, 's1', 'tool/call', { callId: 'c2', name: 'read', arguments: '{"path":"a.txt"}' })

  assert.equal(tracker.callFor('s1', 'c1').name, 'pwsh')
  assert.equal(tracker.callFor('s1', 'c2').name, 'read')
  assert.equal(tracker.callFor('s1', 'missing'), null)
  assert.equal(tracker.callFor('other', 'c1'), null)

  for (let i = 0; i < 12; i += 1) {
    turn(tracker, 's1', 'tool/call', { callId: 'x' + String(i), name: 'pwsh', arguments: '{}' })
  }
  assert.equal(tracker.callFor('s1', 'c1'), null, 'the oldest calls are dropped')
  assert.equal(tracker.callFor('s1', 'x11').name, 'pwsh', 'the newest call is kept')
})

test('ask_user_question parks the session in question state until the tool result', () => {
  const clock = clockTracker()
  const { tracker } = clock
  turn(tracker, 's1', 'turn/start')
  turn(tracker, 's1', 'tool/call', {
    callId: 'q1',
    name: 'ask_user_question',
    arguments: JSON.stringify({
      questions: [{ question: 'Continue?', options: [{ label: 'Yes' }, { label: 'No' }] }],
    }),
  })
  const asking = tracker.sessions.get('s1')
  assert.equal(asking.st, 'question')
  assert.equal(asking.tool, '', 'the truncated tool name is not what the user needs to see')
  assert.equal(asking.q, 'Continue?\n- Yes\n- No')
  assert.equal(asking.tc, 1, 'the call still counts as a tool call')

  const payload = buildPanelState({ sessions: tracker.sessions, now: clock.read() })
  assert.equal(payload.st, 'question')
  assert.equal(payload.s0[0], 'q')
  assert.equal(payload.q, 'Continue?\n- Yes\n- No')
  assert.equal(payload.qi, 0, 'q belongs to the first pushed row')
  assert.equal(payload.ask, '', 'the approval text is a separate field')

  turn(tracker, 's1', 'tool/result', {})
  const answered = tracker.sessions.get('s1')
  assert.equal(answered.st, 'working', 'the turn is still open')
  assert.equal(answered.q, '', 'the question is cleared with its tool call')
  const after = buildPanelState({ sessions: tracker.sessions, now: clock.read() })
  assert.equal(after.q, '')
  assert.equal(after.qi, -1)
})

test('a malformed ask_user_question still shows the question state without text', () => {
  const { tracker } = clockTracker()
  turn(tracker, 's1', 'turn/start')
  turn(tracker, 's1', 'tool/call', { name: 'ask_user_question', arguments: '{broken' })
  assert.equal(tracker.sessions.get('s1').st, 'question')
  const payload = buildPanelState({ sessions: tracker.sessions })
  assert.equal(payload.st, 'question')
  assert.equal(payload.q, '')
  assert.equal(payload.qi, -1)
})

test('question outranks working and the focus falls back to it; eviction spares it', () => {
  const clock = clockTracker()
  const { tracker, advance } = clock
  turn(tracker, 'asking', 'turn/start', {}, 'C:\\work\\gamma')
  turn(tracker, 'asking', 'tool/call', {
    name: 'ask_user_question',
    arguments: '{"questions":[{"question":"Pick one","options":[{"label":"A"}]}]}',
  })
  advance(1)
  turn(tracker, 'busy', 'turn/start', {}, 'C:\\work\\alpha')
  advance(1)
  turn(tracker, 'finished', 'turn/start', {}, 'C:\\work\\beta')
  turn(tracker, 'finished', 'turn/end', { reason: { kind: 'completed' } })

  const payload = buildPanelState({ sessions: tracker.sessions, now: clock.read() })
  assert.equal(payload.st, 'question', 'a waiting question outranks working/done')
  assert.equal(payload.proj, 'gamma', 'focus falls back to the asking session')
  assert.equal(payload.s0[0], 'q')
  assert.equal(payload.q, 'Pick one\n- A')
  assert.equal(payload.qi, 0)
  assert.equal(payload['s' + String(payload.f)].split('|')[1], 'gamma')

  // The question holder is protected from the tracked-session cap exactly like
  // an approval holder: the row must not vanish while the human still owes an answer.
  for (let i = 0; i < 12; i += 1) turn(tracker, 's' + String(i), 'turn/start')
  assert.ok(tracker.sessions.has('asking'), 'the question holder survives eviction')
})

test('approval/asked clears a pending question on the same session', () => {
  const { tracker } = clockTracker()
  turn(tracker, 's1', 'turn/start')
  turn(tracker, 's1', 'tool/call', {
    name: 'ask_user_question',
    arguments: '{"questions":[{"question":"Pick"}]}',
  })
  turn(tracker, 's1', 'approval/asked', { id: 9, toolName: 'run_code' })
  const record = tracker.sessions.get('s1')
  assert.equal(record.st, 'approval')
  assert.equal(record.q, '')
  assert.equal(buildPanelState({ sessions: tracker.sessions }).q, '')
})
