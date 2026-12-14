/**
 * Pure state fold + wire-payload builder for `dsh-panel-esp32`.
 *
 * This module has no dependency on DSH, Cordis, or `serialport`, so both the
 * Host plugin and the standalone `debug.js` can use it, and `node --check` (or
 * a plain `node -e` import) validates it outside the Harness.
 *
 * The panel protocol is v2: one line `@D1|<json>` per push. Every string field
 * is sanitised to printable ASCII (32..126) because the firmware splits
 * `s0..s3` on `|` and `"`.
 *
 * @module dsh-panel-esp32/state
 */

/** Wire protocol version written into every frame. */
export const PROTOCOL_VERSION = 2

/** Hard limits shared with the transport. */
export const MAX_PUSHED_SESSIONS = 4
export const MAX_TRACKED_SESSIONS = 8
export const MAX_FIELD_CHARS = 16
/**
 * Length of the `ask` field: what a pending approval would actually do.
 * The panel pages it (two 25-column lines on page 1, four 38-column lines after
 * that), so this is what fits in roughly two pages.
 */
export const MAX_ASK_CHARS = 200
/**
 * Length of the `q` field: the pending `ask_user_question` text (question,
 * header and option labels). The panel pages it, so this is a safety bound
 * rather than a one-screen limit. UTF-8 is allowed: the firmware has a 16x16
 * CJK bitmap font for this field.
 */
export const MAX_QUESTION_CHARS = 600
/** How many tool calls per session are remembered for approval descriptions. */
const MAX_REMEMBERED_CALLS = 8

/** Single-letter state used inside `s0..s3`. */
export const STATE_LETTER = Object.freeze({
  idle: 'i',
  working: 'w',
  approval: 'a',
  question: 'q',
  done: 'd',
  error: 'e',
})

/**
 * Sort priority: approvals first, then working, done, error, idle.
 * Inside one class the most recently active session comes first.
 */
const PRIORITY = Object.freeze({
  approval: 0,
  question: 1,
  working: 2,
  done: 3,
  error: 4,
  idle: 5,
})

/** Tool names known to change files (used to derive `acts`). */
const FILE_CHANGE_TOOLS = new Set([
  'write',
  'edit',
  'apply_patch',
  'multiedit',
  'multi_edit',
  'notebook_edit',
  'str_replace',
  'str_replace_editor',
  'create_file',
  'delete_file',
  'move_file',
])

/**
 * Tools whose name ends in `_write` but which never touch the worktree.
 *
 * `todo_write` only rewrites the plan, so counting it would make the panel's
 * changed-file counter climb while nothing on disk moved.
 */
const NON_FILE_TOOLS = new Set(['todo_write'])

/**
 * Whether one tool name counts as a file-changing action for `acts`.
 *
 * DSH session events carry no explicit "files changed" record, so `acts` is
 * derived from the tool name that ran. Shell tools (`pwsh`, `bash`) are not
 * counted even when the command writes a file: guessing from arguments is more
 * likely to over-count than to help the panel.
 * @param {unknown} name - tool name from a `tool/call` event.
 * @returns {boolean} true when the call should bump the changed-file counter.
 */
export function isFileChangeTool(name) {
  if (typeof name !== 'string' || name.length === 0) return false
  if (NON_FILE_TOOLS.has(name)) return false
  if (FILE_CHANGE_TOOLS.has(name)) return true
  return /(^|[_-])(write|edit|patch|create|delete|remove|move|rename)([_-]|$)/i.test(name)
}

/**
 * Argument keys that describe *what* a tool call does, most specific first.
 * `command` is what a shell approval is really about; `path` covers file tools.
 */
const ARG_SUMMARY_KEYS = [
  'command',
  'cmd',
  'script',
  'file_path',
  'path',
  'query',
  'url',
  'action',
  'target',
  'name',
]

/**
 * Parse a tool call's `arguments` (a JSON string on the wire) into an object.
 * @param {unknown} args - raw `tool/call` arguments.
 * @returns {object|null} parsed object, or null when there is nothing usable.
 */
function parseArguments(args) {
  if (args !== null && typeof args === 'object') return args
  if (typeof args !== 'string' || args.length === 0) return null
  try {
    const parsed = JSON.parse(args)
    return parsed !== null && typeof parsed === 'object' ? parsed : null
  } catch {
    return { command: args } // a bare command string is still worth showing
  }
}

/**
 * One-line summary of a tool call: `<tool>: <most informative argument>`.
 *
 * This is what the panel shows while an approval is pending. DSH's approval
 * request only carries a tool name and a generic reason, so without this the
 * user is asked to allow something they cannot see.
 *
 * @param {unknown} call - `{ name, arguments }` remembered from `tool/call`.
 * @returns {string} summary, possibly empty.
 */
export function summarizeToolCall(call) {
  if (call === null || typeof call !== 'object') return ''
  const name = typeof call.name === 'string' ? call.name : ''
  const args = parseArguments(call.arguments)
  let detail = ''
  if (args !== null) {
    for (const key of ARG_SUMMARY_KEYS) {
      const value = args[key]
      if (typeof value === 'string' && value.trim().length > 0) {
        detail = value.trim()
        break
      }
    }
  }
  const text = detail.length === 0 ? name : (name.length === 0 ? detail : name + ': ' + detail)
  return text.split(/\r?\n/)[0]
}

/**
 * The line the panel shows for a pending approval.
 *
 * Prefers the tool call itself (what would run) over DSH's generic reason, and
 * falls back through the request's own text so an unusual approval still says
 * something rather than nothing.
 *
 * @param {{toolName?: string, reason?: string, displayReason?: object}} request - approval request.
 * @param {{name?: string, arguments?: unknown}|null} [call] - matching `tool/call`.
 * @returns {string} one line, before ASCII sanitising.
 */
export function describeApproval(request, call) {
  const summary = summarizeToolCall(call)
  if (summary.length > 0) return summary
  const req = request !== null && typeof request === 'object' ? request : {}
  const display = req.displayReason !== null && typeof req.displayReason === 'object' ? req.displayReason : null
  const localized = display !== null && typeof display.en === 'string' ? display.en : ''
  for (const candidate of [req.reason, localized, req.toolName]) {
    if (typeof candidate === 'string' && candidate.trim().length > 0) {
      return candidate.trim().split(/\r?\n/)[0]
    }
  }
  return ''
}

/**
 * Sanitise one device-bound string.
 *
 * Order follows the protocol definition: strip non-printable ASCII, collapse
 * whitespace, neutralise the `|`, `"` and `\` separators, then truncate.
 * @param {unknown} value - raw value (any type).
 * @param {number} [maxLength] - maximum characters to keep.
 * @returns {string} printable ASCII text without protocol separators.
 */
export function sanitizeText(value, maxLength = MAX_FIELD_CHARS) {
  if (value === null || value === undefined) return ''
  const text = String(value)
    // Whitespace becomes a separator before the printable filter runs; otherwise
    // a tab or a newline would be deleted outright and glue two words together.
    .replace(/[\t\n\r\f\v]+/g, ' ')
    .replace(/[^\x20-\x7e]/g, '')
    .replace(/\s+/g, ' ')
    .replace(/[|"\\]/g, ' ')
  const limit = Number.isFinite(maxLength) && maxLength > 0 ? Math.floor(maxLength) : MAX_FIELD_CHARS
  return text.slice(0, limit).trim()
}

/**
 * Sanitise the question text the panel prints during an `ask_user_question`.
 *
 * Unlike `sanitizeText` this keeps UTF-8 (the firmware renders CJK with its own
 * bitmap font) and keeps line breaks, because the question, its header and
 * each option label arrive on separate lines. Double quotes, `|` and
 * backslashes are replaced because the firmware's tiny JSON reader only needs
 * to decode JSON's `\n` escape: with those characters gone the only escape the
 * serializer can emit for this field is a newline. Lone surrogates are dropped
 * so JSON.stringify never has to fall back to `\uXXXX`.
 *
 * @param {unknown} value - raw question text.
 * @param {number} [maxLength] - maximum code points to keep.
 * @returns {string} printable text with newlines, bounded and trimmed.
 */
export function sanitizeQuestion(value, maxLength = MAX_QUESTION_CHARS) {
  if (value === null || value === undefined) return ''
  let text = String(value)
    .replace(/\r\n?/g, '\n')
    .replace(/\t/g, ' ')
    .replace(/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f-\u009f]/g, '')
    .replace(/["|\\]/g, ' ')
    .replace(/[\uD800-\uDFFF]/gu, '')
  text = text
    .replace(/[ \u3000]+/g, ' ')
    .replace(/ *\n */g, '\n')
    .replace(/\n{3,}/g, '\n\n')
    .trim()
  const limit = Number.isFinite(maxLength) && maxLength > 0 ? Math.floor(maxLength) : MAX_QUESTION_CHARS
  const chars = Array.from(text)
  if (chars.length > limit) text = chars.slice(0, limit).join('').replace(/[ \n]+$/, '')
  return text
}

/**
 * Turn one `ask_user_question` tool call into the text the panel shows.
 *
 * One question per block: a numbered/headed prompt line, then each option label
 * on its own `- ` line. Option descriptions are omitted: they are long and the
 * panel only needs to say what is being asked; the answer is given on the PC.
 * The panel is read-only here, so nothing in this text is an action label.
 *
 * @param {unknown} args - `arguments` from the `tool/call` event (JSON string or object).
 * @returns {string} newline-separated text, or '' when the arguments are unusable.
 */
export function formatQuestion(args) {
  const parsed = parseArguments(args)
  const questions = parsed !== null && Array.isArray(parsed.questions) ? parsed.questions : []
  const lines = []
  const total = questions.length
  questions.forEach((item, index) => {
    if (item === null || typeof item !== 'object') return
    const header = typeof item.header === 'string' ? item.header.trim() : ''
    const text = typeof item.question === 'string' ? item.question.trim() : ''
    if (text.length > 0 || header.length > 0) {
      let title = ''
      if (total > 1) title += String(index + 1) + '/' + String(total) + ' '
      if (header.length > 0) title += header + ': '
      title += text
      lines.push(title.trimEnd())
    }
    const options = Array.isArray(item.options) ? item.options : []
    for (const option of options) {
      const label = option !== null && typeof option === 'object' ? option.label : option
      if (typeof label === 'string' && label.trim().length > 0) lines.push('- ' + label.trim())
    }
  })
  return lines.join('\n')
}

/**
 * Last path segment of a session working directory.
 * @param {unknown} cwd - absolute directory from `session.header.cwd`.
 * @returns {string} last segment, or `''` when there is none.
 */
export function projectName(cwd) {
  if (typeof cwd !== 'string' || cwd.length === 0) return ''
  const parts = cwd.split(/[\\/]+/).filter((part) => part.length > 0)
  return parts.length === 0 ? '' : parts[parts.length - 1]
}

/**
 * Seconds spent in the current turn: live while the turn is open, frozen once
 * it ended (`t0` is cleared at `turn/end`).
 * @param {object} record - tracked session record.
 * @param {number} now - current epoch milliseconds.
 * @returns {number} non-negative whole seconds.
 */
export function elapsedSeconds(record, now) {
  if (!record) return 0
  if (record.t0 > 0) {
    const live = Math.floor((now - record.t0) / 1000)
    return live > 0 ? live : 0
  }
  const frozen = Number(record.elapsed)
  return Number.isFinite(frozen) && frozen > 0 ? Math.floor(frozen) : 0
}

function compareRecords(left, right) {
  const leftPriority = PRIORITY[left.st] ?? PRIORITY.idle
  const rightPriority = PRIORITY[right.st] ?? PRIORITY.idle
  if (leftPriority !== rightPriority) return leftPriority - rightPriority
  return right.lastSeen - left.lastSeen
}

/**
 * In-memory fold of `session/event` traffic into one record per Session.
 *
 * Records are a derived cache only: nothing here is persisted, and a restart
 * rebuilds them from the next events. `onEvent` never throws, because it runs
 * inside a host event listener.
 */
export class SessionTracker {
  /**
   * @param {{ now?: () => number, maxTracked?: number }} [options] - injectable
   * clock (tests / debug.js) and tracked-session cap.
   */
  constructor(options = {}) {
    this.now = typeof options.now === 'function' ? options.now : Date.now
    const maxTracked = Number(options.maxTracked)
    this.maxTracked = Number.isFinite(maxTracked) && maxTracked > 0
      ? Math.floor(maxTracked)
      : MAX_TRACKED_SESSIONS
    /** @type {Map<string, object>} session id -> record. */
    this.sessions = new Map()
  }

  _createRecord(id, session, now) {
    return {
      id,
      /** Last path segment of session.header.cwd, unsanitised. */
      proj: projectName(session && session.header ? session.header.cwd : ''),
      st: 'idle',
      /** Turn start (epoch ms), 0 while no turn is open. */
      t0: 0,
      /** Frozen turn length in seconds, used after turn/end. */
      elapsed: 0,
      tc: 0,
      acts: 0,
      tool: '',
      lastSeen: now,
      /** DSH approval request id currently parked on this session, '' if none. */
      approvalId: '',
      /** Pending `ask_user_question` text for the panel, '' when none. */
      q: '',
      /** callId -> { name, arguments }, so an approval can say what it is for. */
      calls: new Map(),
    }
  }

  _evict(protectedId) {
    while (this.sessions.size > this.maxTracked) {
      let victim = null
      for (const [id, record] of this.sessions) {
        if (id === protectedId) continue
        if (record.approvalId) continue
        if (record.st === 'question') continue
        if (victim === null || record.lastSeen < victim.record.lastSeen) victim = { id, record }
      }
      if (victim === null) break
      this.sessions.delete(victim.id)
    }
  }

  /**
   * Ensure a session is tracked, using only an id and (optionally) its cwd.
   * @param {string} id - session id.
   * @param {string} [cwd] - session working directory when known.
   * @returns {object|null} the record, or null for an invalid id.
   */
  noteSession(id, cwd) {
    if (typeof id !== 'string' || id.length === 0) return null
    const now = this.now()
    let record = this.sessions.get(id)
    if (record === undefined) {
      record = this._createRecord(id, { header: { cwd } }, now)
      this.sessions.set(id, record)
      this._evict(id)
    } else if (typeof cwd === 'string' && cwd.length > 0 && record.proj === '') {
      record.proj = projectName(cwd)
    }
    return record
  }

  /**
   * Fold one committed session event into the matching record.
   * @param {{ id: string, header?: { cwd?: string } }} session - host Session.
   * @param {{ type?: string, data?: object }} event - appended SessionEvent.
   * @returns {void}
   */
  onEvent(session, event) {
    try {
      if (!session || !event || typeof session.id !== 'string') return
      const id = session.id
      const now = this.now()
      let record = this.sessions.get(id)
      if (record === undefined) {
        record = this._createRecord(id, session, now)
        this.sessions.set(id, record)
      }
      record.lastSeen = now
      const data = event.data && typeof event.data === 'object' ? event.data : {}
      switch (event.type) {
        case 'turn/start':
          record.st = 'working'
          record.t0 = now
          record.elapsed = 0
          record.tc = 0
          record.acts = 0
          record.tool = ''
          record.approvalId = ''
          record.q = ''
          break
        case 'turn/end':
          record.elapsed = elapsedSeconds(record, now)
          record.t0 = 0
          record.tool = ''
          record.approvalId = ''
          record.q = ''
          record.st = data.reason && data.reason.kind === 'completed' ? 'done' : 'error'
          break
        case 'tool/call': {
          record.tc += 1
          record.tool = typeof data.name === 'string' ? data.name : ''
          if (isFileChangeTool(record.tool)) record.acts += 1
          if (record.st !== 'approval') record.st = 'working'
          this._rememberCall(record, data)
          // `ask_user_question` blocks the turn until the human answers: the
          // panel gets its own state (and the question text), so it no longer
          // looks like an ordinary working tool call.
          if (record.tool === 'ask_user_question' && record.st !== 'approval') {
            record.q = formatQuestion(data.arguments)
            record.st = 'question'
            record.tool = ''
          }
          break
        }
        case 'tool/result':
          record.tool = ''
          if (record.st === 'question') {
            record.q = ''
            record.st = record.t0 > 0 ? 'working' : 'idle'
          }
          break
        case 'approval/asked':
          record.st = 'approval'
          record.approvalId = data.id === undefined || data.id === null ? '' : String(data.id)
          record.q = ''
          if (typeof data.toolName === 'string' && data.toolName.length > 0) record.tool = data.toolName
          break
        case 'approval/decided':
          record.approvalId = ''
          if (record.st === 'approval') record.st = record.t0 > 0 ? 'working' : 'idle'
          break
        default:
          break
      }
      this._evict(id)
    } catch {
      // A listener must never throw into the host event bus.
    }
  }

  /**
   * Drop one session (for example when it left the live registry).
   * @param {string} id - session id.
   * @returns {void}
   */
  onRemoved(id) {
    if (id === undefined || id === null) return
    try {
      this.sessions.delete(String(id))
    } catch {
      // ignore
    }
  }

  /**
   * Remember one tool call so an later approval can be described.
   *
   * Only the last few calls per session are kept: an approval arrives for a call
   * that just started, and a long turn would otherwise grow this without bound.
   * @param {object} record - tracked session record.
   * @param {object} data - `tool/call` event data.
   * @returns {void}
   */
  _rememberCall(record, data) {
    if (data === null || data === undefined) return
    const callId = data.callId === undefined || data.callId === null ? '' : String(data.callId)
    if (callId.length === 0) return
    record.calls.set(callId, {
      name: typeof data.name === 'string' ? data.name : '',
      arguments: data.arguments,
    })
    while (record.calls.size > MAX_REMEMBERED_CALLS) {
      const oldest = record.calls.keys().next()
      if (oldest.done === true) break
      record.calls.delete(oldest.value)
    }
  }

  /**
   * The remembered call an approval request belongs to.
   * @param {string} id - session id.
   * @param {unknown} callId - `ApprovalRequestEvent.callId`.
   * @returns {{name: string, arguments: unknown}|null} the call, or null.
   */
  callFor(id, callId) {
    if (id === undefined || id === null || callId === undefined || callId === null) return null
    const record = this.sessions.get(String(id))
    if (record === undefined || !(record.calls instanceof Map)) return null
    return record.calls.get(String(callId)) ?? null
  }

  /**
   * The user saw the finished/errored turn on the panel and tapped OK.
   *
   * Clearing it here (rather than ignoring the tap) is what makes the button
   * feel alive: without it the panel keeps showing DONE and the OK button looks
   * broken, because nothing in DSH itself would ever move that state. The next
   * `turn/start` sets the state again, so nothing is lost.
   *
   * @param {string} id - session id.
   * @returns {boolean} whether a finished state was actually cleared.
   */
  acknowledge(id) {
    if (id === undefined || id === null) return false
    try {
      const record = this.sessions.get(String(id))
      if (record === undefined) return false
      if (record.st !== 'done' && record.st !== 'error') return false
      record.st = 'idle'
      record.tool = ''
      return true
    } catch {
      return false
    }
  }
}

/**
 * The session rows the panel is showing, in wire order (`s0` first).
 *
 * Sorting: approval → working → done → error → idle, most recent first. The
 * record with a parked approval is always kept visible (it replaces the last
 * row when it would otherwise be pushed off the list). `f` in the payload and
 * the row index the device reports back in an `ack` both index into this list,
 * so the push and the device event have to agree on it.
 *
 * @param {Map<string, object>|Iterable<object>} [sessions] - tracked records.
 * @param {string|null} [focusedId] - session the transport wants focused.
 * @returns {{pushed: object[], focused: object|undefined}} rows and focus.
 */
export function orderedSessions(sessions, focusedId = null) {
  const source = sessions instanceof Map ? [...sessions.values()] : [...(sessions ?? [])]
  const tracked = source.filter((record) => record && typeof record === 'object')
  tracked.sort(compareRecords)

  const wantedId = typeof focusedId === 'string' && focusedId.length > 0 ? focusedId : ''
  let focused = wantedId ? tracked.find((record) => record.id === wantedId) : undefined
  if (focused === undefined) focused = tracked.find((record) => record.approvalId)
  if (focused === undefined) focused = tracked.find((record) => record.st === 'question')
  if (focused === undefined && tracked.length > 0) {
    focused = [...tracked].sort((left, right) => right.lastSeen - left.lastSeen)[0]
  }

  const pushed = tracked.slice(0, MAX_PUSHED_SESSIONS)
  if (focused !== undefined && !pushed.includes(focused)) {
    if (pushed.length === 0) pushed.push(focused)
    else pushed[pushed.length - 1] = focused
    pushed.sort(compareRecords)
  }
  return { pushed, focused }
}

/**
 * Build the protocol-v2 payload object (key order is the wire order).
 * @param {{
 *   sessions?: Map<string, object>|Iterable<object>,
 *   now?: number,
 *   seq?: number,
 *   aid?: number,
 *   ask?: string,
 *   focusedId?: string|null,
 * }} input - tracker sessions and the plugin-owned push fields.
 * @returns {object} payload ready for `JSON.stringify`.
 */
export function buildPanelState(input = {}) {
  const now = Number.isFinite(input.now) ? input.now : Date.now()
  const { pushed, focused } = orderedSessions(input.sessions, input.focusedId)

  const aidValue = Number.isFinite(Number(input.aid)) && Number(input.aid) > 0
    ? Math.floor(Number(input.aid))
    : 0
  const seqValue = Number.isFinite(Number(input.seq)) && Number(input.seq) >= 1
    ? Math.floor(Number(input.seq))
    : 1

  const payload = {
    v: PROTOCOL_VERSION,
    seq: seqValue,
    st: focused === undefined ? 'idle' : focused.st,
    proj: focused === undefined ? '' : sanitizeText(focused.proj),
    tool: focused === undefined ? '' : sanitizeText(focused.tool),
    el: focused === undefined ? 0 : elapsedSeconds(focused, now),
    tc: focused === undefined ? 0 : Math.max(0, Math.floor(Number(focused.tc) || 0)),
    acts: focused === undefined ? 0 : Math.max(0, Math.floor(Number(focused.acts) || 0)),
    n: pushed.length,
    f: focused === undefined ? 0 : Math.max(0, pushed.indexOf(focused)),
    aid: aidValue,
    ask: sanitizeText(input.ask, MAX_ASK_CHARS),
  }
  // The question text is addressed to one row: `qi` is its index in `s0..s3`,
  // `q` is the text. The device shows `q` only while that row is on screen.
  const questionRecord = focused !== undefined && focused.st === 'question' && focused.q
    ? focused
    : pushed.find((record) => record.st === 'question' && typeof record.q === 'string' && record.q.length > 0)
  payload.q = questionRecord === undefined ? '' : sanitizeQuestion(questionRecord.q, MAX_QUESTION_CHARS)
  payload.qi = questionRecord === undefined ? -1 : pushed.indexOf(questionRecord)

  pushed.forEach((record, index) => {
    const letter = STATE_LETTER[record.st] ?? STATE_LETTER.idle
    const fields = [
      letter,
      sanitizeText(record.proj),
      sanitizeText(record.tool),
      String(elapsedSeconds(record, now)),
      String(Math.max(0, Math.floor(Number(record.tc) || 0))),
      String(Math.max(0, Math.floor(Number(record.acts) || 0))),
    ]
    payload['s' + String(index)] = fields.join('|')
  })

  return payload
}
