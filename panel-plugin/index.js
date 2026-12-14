/**
 * dsh-panel-esp32 — Host plugin for the ESP32-S3-BOX-3 status panel.
 *
 * Two directions, one plugin:
 *   - out: `session/event` -> a compact protocol-v2 state line (`@D1|<json>`)
 *     on USB serial, sent immediately on change plus a 1 s heartbeat;
 *   - in:  `@H1|` device events -> real DSH decisions on the
 *     `approval/request` waterfall (the panel holds the request first —
 *     `panelHoldMs`, default 30 s — and hands it to the desktop GUI when
 *     nothing is tapped).
 *
 * The serial link is strictly optional. `serialport` is resolved lazily, and a
 * missing module or native binding is logged once and then ignored: the plugin
 * stays loaded, approvals keep going to the GUI, and the Host is never
 * destabilised by a serial error.
 *
 * Everything is registered through `ctx.effect` / `ctx.on`, so an unload or a
 * live reload leaves no open port, timer, or listener behind.
 *
 * @module dsh-panel-esp32
 */

import { appendFileSync, existsSync, readFileSync, statSync, writeFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { dirname, join } from 'node:path'
import { StringDecoder } from 'node:string_decoder'
import { fileURLToPath } from 'node:url'

import { SessionTracker, buildPanelState, describeApproval, orderedSessions } from './state.js'

const PACKAGE = 'dsh-panel-esp32'

/**
 * The repository this plugin is linked from (`<project>/panel-plugin/index.js`).
 *
 * The pause file and the trace live next to `firmware/`, not inside the plugin,
 * so the two default paths are derived instead of hard-coded: moving the project
 * (this one lives under a non-ASCII path on OneDrive) keeps both working.
 */
const PROJECT_DIR = dirname(dirname(fileURLToPath(import.meta.url)))
const DEFAULT_PAUSE_FILE = join(PROJECT_DIR, '.bridge-pause')


/**
 * Hardware bring-up trace. The panel is a serial device with no other way to
 * observe it, so the interesting events (every device frame, every approval
 * state transition, every port open/close) go to a plain text file next to the
 * project. It is appended to, rotated at 256 KiB, and every failure is
 * swallowed: tracing must never affect the panel or the host.
 *
 * `DSH_PANEL_TRACE` overrides the path; the offline tests point it at a temp
 * file so the real trace stays a pure hardware record.
 */
const TRACE_PATH = typeof process.env.DSH_PANEL_TRACE === 'string' && process.env.DSH_PANEL_TRACE.length > 0
  ? process.env.DSH_PANEL_TRACE
  : join(PROJECT_DIR, '.panel-node.log')
const TRACE_MAX_BYTES = 262144

/**
 * Rotate the trace to `<path>.1` once it passes the cap.
 *
 * Truncating in place used to throw the whole file away, which lost exactly the
 * lines the trace exists for: `serial/open` and the first device frames after a
 * flash. One segment of history is kept instead, so the previous segment can
 * still be read after a rotation.
 * @returns {void}
 */
function rotateTrace() {
  let size = 0
  try {
    size = statSync(TRACE_PATH).size
  } catch {
    return
  }
  if (size <= TRACE_MAX_BYTES) return
  try {
    writeFileSync(TRACE_PATH + '.1', readFileSync(TRACE_PATH))
  } catch {
    // rotation is best effort; the append below still has to work
  }
  try {
    writeFileSync(TRACE_PATH, '')
  } catch {
    // ignore
  }
}

function trace(tag, detail) {
  try {
    rotateTrace()
    const suffix = detail === undefined ? '' : ' ' + String(detail)
    appendFileSync(TRACE_PATH, new Date().toISOString() + ' ' + tag + suffix + '\n')
  } catch {
    // tracing is best effort
  }
}

/** Reconnect cadence while the port is closed. */
const RECONNECT_MS = 3000
/** Heartbeat cadence: one forced frame per second. */
const HEARTBEAT_MS = 1000
/** Minimum gap between two writes (~16 frames/s, below the panel's 20/s cap). */
const MIN_WRITE_GAP_MS = 60
/** How long the panel keeps an approval exclusively before handing it to the
 * desktop GUI.
 *
 * DSH cannot retract a GUI prompt once shown, so the GUI is not started until
 * the panel gives the request back: a panel tap therefore never leaves a stale
 * "allow / deny" card behind. Configurable as `panelHoldMs`. */
const PANEL_HOLD_MS = 30000
/** How many approvals may wait for the panel. Beyond this they go straight to
 * the desktop GUI: the panel shows one decision at a time, in arrival order. */
const MAX_QUEUED_APPROVALS = 4
/** Longest device line accepted from the panel; longer lines are dropped. */
const MAX_LINE_CHARS = 1024
/** Retry cadence after `serialport` itself failed to load (not just open). */
const SERIAL_LOAD_RETRY_MS = 30000
/** Pause-file poll cadence (and the port-state tick). */
const TICK_MS = 1000

const TARGET_VENDOR_ID = '303A'
const TARGET_PRODUCT_ID = '1001'

const SERIAL_PORT_NAMES = ['serialport']
const SCHEMA_MODULE_NAMES = ['@deepseek-ai/schemastery', 'schemastery']

/**
 * Resolve schemastery at runtime: a profile-installed bundle may see either the
 * scoped or the unscoped package name, and a plain static import cannot be
 * made conditional. A miss is not fatal; `Config` then stays undeclared and
 * `apply` falls back to the documented defaults.
 * @returns {Promise<object|null>} schemastery namespace, or null.
 */
async function resolveSchemaModule() {
  for (const name of SCHEMA_MODULE_NAMES) {
    try {
      const loaded = await import(name)
      const candidate = loaded && loaded.default ? loaded.default : loaded
      if (candidate && typeof candidate.object === 'function') return candidate
    } catch {
      // try the next spelling
    }
  }
  try {
    const require = createRequire(import.meta.url)
    for (const name of SCHEMA_MODULE_NAMES) {
      try {
        const loaded = require(name)
        const candidate = loaded && loaded.default ? loaded.default : loaded
        if (candidate && typeof candidate.object === 'function') return candidate
      } catch {
        // try the next spelling
      }
    }
  } catch {
    // createRequire itself is unavailable
  }
  return null
}

const schema = await resolveSchemaModule()

/**
 * Build the Config schema defensively: a schema library that resolves but lacks
 * one of these builders must not fail the module import (which the host would
 * only report as "failed to import", hiding the real cause).
 * @returns {object|undefined} schemastery schema, or undefined for defaults-only mode.
 */
function buildConfigSchema() {
  if (schema === null) return undefined
  try {
    return schema.object({
      /** Serial path; `''` auto-detects the ESP32-S3-BOX-3 (VID 303A / PID 1001). */
      port: schema.string().default(''),
      /** CDC baud rate; ignored by true USB CDC ACM but harmless and required by the API. */
      baudRate: schema.natural().default(115200),
      /** Turn the whole bridge off without uninstalling it. */
      enabled: schema.boolean().default(true),
      /** While this file exists the port is closed so esptool can take COM6. */
      pauseFile: schema.string().default(DEFAULT_PAUSE_FILE),
      /** Milliseconds the panel keeps an approval before the desktop GUI gets it. */
      panelHoldMs: schema.natural().default(PANEL_HOLD_MS),
      /** Verbose per-frame / per-event logging. */
      debug: schema.boolean().default(false),
    })
  } catch {
    return undefined
  }
}

/**
 * Plugin configuration. Declared only when schemastery resolves; the host then
 * validates the row's `config` at activation and fills these defaults.
 * `apply` still normalises defensively, because a degraded profile or an older
 * host may hand over a partial object.
 */
export const Config = buildConfigSchema()

/** @param {unknown} error - anything thrown. @returns {string} one-line reason. */
function errorText(error) {
  if (error === null || error === undefined) return 'unknown error'
  if (typeof error === 'string') return error.slice(0, 200)
  const message = error.message !== undefined ? error.message : error.code
  return String(message === undefined ? error : message).split('\n')[0].slice(0, 200)
}

/**
 * Non-blocking sleep whose timer never keeps the Host process alive.
 * @param {number} ms - delay.
 * @returns {Promise<void>} resolves after the delay.
 */
function delay(ms) {
  return new Promise((resolve) => {
    const timer = setTimeout(resolve, ms)
    if (timer && typeof timer.unref === 'function') timer.unref()
  })
}

/**
 * Plugin-scoped logger with a package prefix.
 * @param {object} ctx - Cordis context (may be a degraded stand-in).
 * @param {boolean} debug - whether debug records are emitted.
 * @returns {{info: Function, warn: Function, error: Function, debug: Function}} logger.
 */
function createLogger(ctx, debug) {
  const service = ctx && ctx.logger ? ctx.logger : null
  const emit = (method, parts) => {
    if (service === null) return
    try {
      const fn = service[method]
      // '%s' keeps the message verbatim: a path containing '%s' must not become
      // a printf placeholder for the host logger.
      if (typeof fn === 'function') fn.call(service, '%s', '[' + PACKAGE + '] ' + parts.join(' '))
    } catch {
      // logging must never break the caller
    }
  }
  return {
    info: (...parts) => emit('info', parts),
    warn: (...parts) => emit('warn', parts),
    error: (...parts) => emit('error', parts),
    debug: debug ? (...parts) => emit('debug', parts) : () => {},
  }
}

/**
 * Normalise the row config into the shape the rest of the plugin reads.
 * @param {unknown} raw - config passed to `apply`.
 * @returns {{port: string, baudRate: number, enabled: boolean, pauseFile: string, debug: boolean}} config.
 */
function normalizeConfig(raw) {
  const input = raw && typeof raw === 'object' ? raw : {}
  const baudRate = Number(input.baudRate)
  const panelHoldMs = Number(input.panelHoldMs)
  return {
    port: typeof input.port === 'string' ? input.port : '',
    baudRate: Number.isFinite(baudRate) && baudRate > 0 ? Math.floor(baudRate) : 115200,
    enabled: input.enabled === undefined ? true : Boolean(input.enabled),
    pauseFile: typeof input.pauseFile === 'string' ? input.pauseFile : DEFAULT_PAUSE_FILE,
    panelHoldMs: Number.isFinite(panelHoldMs) && panelHoldMs > 0 ? Math.floor(panelHoldMs) : PANEL_HOLD_MS,
    debug: Boolean(input.debug),
  }
}

/**
 * Watch an approval request's AbortSignal without leaking a listener.
 * @param {AbortSignal|undefined} signal - request lifetime.
 * @returns {{promise: Promise<void>, dispose: () => void}} abort race + cleanup.
 */
function watchAbort(signal) {
  let listener = null
  const promise = new Promise((resolve) => {
    if (signal === undefined || signal === null) return
    if (signal.aborted === true) {
      resolve()
      return
    }
    listener = () => resolve()
    try {
      signal.addEventListener('abort', listener, { once: true })
    } catch {
      listener = null
    }
  })
  return {
    promise,
    dispose: () => {
      if (listener === null) return
      try {
        signal.removeEventListener('abort', listener)
      } catch {
        // signal already gone
      }
    },
  }
}

/**
 * One reconnecting USB-serial link with a line codec.
 *
 * Owns `serialport` resolution, auto-detection, the `.bridge-pause` gate, the
 * `@H1|` line reader, and down-notification for approvals that are waiting on
 * a decision when the cable disappears.
 */
class SerialLink {
  /**
   * @param {object} options - wiring.
   * @param {object} options.config - normalised plugin config.
   * @param {object} options.log - plugin logger.
   * @param {(message: object) => void} options.onEvent - decoded `@H1|` event.
   * @param {() => void} options.onOpen - called after the port opens.
   */
  constructor(options) {
    this.config = options.config
    this.log = options.log
    this.onEvent = options.onEvent
    this.onOpen = options.onOpen

    this.SerialPort = null
    this.port = null
    this.stopped = true
    this.opening = false
    this.ticking = false
    this.nextAttemptAt = 0
    this.nextLoadAttemptAt = 0
    this.loadWarned = false
    this.loadError = null
    this.errorLoggedAt = 0
    this.tickTimer = null
    this.decoder = null
    this.buffer = ''
    this.dropping = false
    this.downWaiters = new Set()
  }

  /** Start the 1 s maintenance tick and try to connect immediately. */
  start() {
    if (!this.stopped) return
    this.stopped = false
    this.tickTimer = setInterval(() => {
      void this._tick()
    }, TICK_MS)
    if (this.tickTimer && typeof this.tickTimer.unref === 'function') this.tickTimer.unref()
    void this._tick()
  }

  /** Stop the tick, close the port, and resolve every waiting "link down". */
  stop() {
    this.stopped = true
    if (this.tickTimer !== null) {
      clearInterval(this.tickTimer)
      this.tickTimer = null
    }
    this._closePort('plugin disposed')
    this.buffer = ''
    this.decoder = null
    this._notifyDown()
  }

  /** @returns {boolean} true when a port is open and usable. */
  isOpen() {
    return this.port !== null && this.port.isOpen === true
  }

  /**
   * Promise that resolves the next time this link drops while open.
   * @returns {{promise: Promise<void>, resolve: (() => void)|null}} waiter; release it with `releaseWaiter`.
   */
  whenDown() {
    const waiter = { promise: null, resolve: null }
    waiter.promise = new Promise((resolve) => {
      waiter.resolve = resolve
    })
    if (!this.isOpen()) {
      waiter.resolve()
      return waiter
    }
    this.downWaiters.add(waiter)
    return waiter
  }

  /**
   * Forget one down waiter so a finished race cannot leak.
   * @param {{promise: Promise<void>, resolve: (() => void)|null}|null} waiter - from `whenDown`.
   * @returns {void}
   */
  releaseWaiter(waiter) {
    if (waiter) this.downWaiters.delete(waiter)
  }

  /**
   * Write one protocol line. Failures are reported through the error path and
   * never thrown at the caller.
   * @param {string} line - complete `@D1|...\n` frame.
   * @returns {boolean} true when handed to the port.
   */
  writeLine(line) {
    if (!this.isOpen()) return false
    const port = this.port
    try {
      port.write(line, (error) => {
        if (error) this._onError(error)
      })
      return true
    } catch (error) {
      this._onError(error)
      return false
    }
  }

  _notifyDown() {
    const waiters = [...this.downWaiters]
    this.downWaiters.clear()
    for (const waiter of waiters) {
      try {
        if (typeof waiter.resolve === 'function') waiter.resolve()
      } catch {
        // waiter already settled
      }
    }
  }

  _pauseFilePresent() {
    const file = this.config.pauseFile
    if (typeof file !== 'string' || file.length === 0) return false
    try {
      return existsSync(file)
    } catch {
      return false
    }
  }

  async _tick() {
    if (this.stopped || this.ticking) return
    this.ticking = true
    try {
      if (this._pauseFilePresent()) {
        if (this.isOpen() || this.opening) {
          this.log.info('pause file present, serial link closed for external flashing')
          this._closePort('pause file')
        }
        this.nextAttemptAt = 0
        return
      }
      if (this.isOpen() || this.opening) return
      if (Date.now() < this.nextAttemptAt) return
      this.nextAttemptAt = Date.now() + RECONNECT_MS
      await this._open()
    } catch (error) {
      this.log.warn('serial maintenance tick failed:', errorText(error))
    } finally {
      this.ticking = false
    }
  }

  async _loadModule() {
    if (this.SerialPort !== null) return this.SerialPort
    if (Date.now() < this.nextLoadAttemptAt) return null
    let lastError = null
    for (const name of SERIAL_PORT_NAMES) {
      try {
        const loaded = await import(name)
        const candidate = loaded && loaded.SerialPort
          ? loaded.SerialPort
          : loaded && loaded.default && loaded.default.SerialPort
            ? loaded.default.SerialPort
            : null
        if (typeof candidate === 'function') {
          this.SerialPort = candidate
          return candidate
        }
      } catch (error) {
        lastError = error
      }
      try {
        const require = createRequire(import.meta.url)
        const loaded = require(name)
        const candidate = loaded && loaded.SerialPort
          ? loaded.SerialPort
          : loaded && loaded.default && loaded.default.SerialPort
            ? loaded.default.SerialPort
            : null
        if (typeof candidate === 'function') {
          this.SerialPort = candidate
          return candidate
        }
      } catch (error) {
        lastError = error
      }
    }
    this.loadError = lastError
    this.nextLoadAttemptAt = Date.now() + SERIAL_LOAD_RETRY_MS
    if (!this.loadWarned) {
      this.loadWarned = true
      this.log.warn(
        'serialport unavailable, serial I/O stays off until it loads (',
        errorText(lastError),
        '). The plugin stays loaded; approvals fall back to the desktop GUI.',
      )
    }
    return null
  }

  async _resolvePath(SerialPort) {
    if (typeof this.config.port === 'string' && this.config.port.length > 0) return this.config.port
    let ports = []
    try {
      ports = await SerialPort.list()
    } catch (error) {
      this.log.debug('SerialPort.list failed:', errorText(error))
      return ''
    }
    if (!Array.isArray(ports)) return ''
    const hex = (value) => String(value === undefined || value === null ? '' : value).trim().toUpperCase()
    const target = ports.find((info) => info
      && hex(info.vendorId) === TARGET_VENDOR_ID
      && hex(info.productId) === TARGET_PRODUCT_ID)
    if (target && typeof target.path === 'string' && target.path.length > 0) return target.path
    const comPorts = ports.filter((info) => info && typeof info.path === 'string' && /^COM\d+$/i.test(info.path))
    return comPorts.length === 1 ? comPorts[0].path : ''
  }

  async _open() {
    if (this.opening) return
    this.opening = true
    let port = null
    try {
      const SerialPort = await this._loadModule()
      if (SerialPort === null) return
      const path = await this._resolvePath(SerialPort)
      if (path.length === 0) {
        this.log.debug('no ESP32 panel found (VID 303A / PID 1001, or a single COM port)')
        return
      }
      port = new SerialPort({ path, baudRate: this.config.baudRate, autoOpen: false })
      port.on('data', (chunk) => this._onData(chunk))
      port.on('error', (error) => this._onError(error))
      port.on('close', () => this._onClose(port))
      await new Promise((resolve, reject) => {
        port.open((error) => {
          if (error) reject(error)
          else resolve()
        })
      })
      if (this.stopped || this._pauseFilePresent()) {
        this._discardPort(port)
        return
      }
      this.port = port
      this.decoder = new StringDecoder('utf8')
      this.buffer = ''
      this.dropping = false
      this.log.info('serial link open:', path, '@', String(this.config.baudRate), 'baud')
      trace('serial/open', path + ' @' + String(this.config.baudRate))
      if (typeof this.onOpen === 'function') {
        try {
          this.onOpen()
        } catch (error) {
          this.log.debug('link-open callback failed:', errorText(error))
        }
      }
    } catch (error) {
      if (port !== null) this._discardPort(port)
      const now = Date.now()
      if (now - this.errorLoggedAt > 30000) {
        this.errorLoggedAt = now
        this.log.warn('serial open failed:', errorText(error), '(retrying every', String(RECONNECT_MS / 1000), 's)')
        trace('serial/open-failed', errorText(error))
      }
    } finally {
      this.opening = false
    }
  }

  _discardPort(port) {
    try {
      port.removeAllListeners()
    } catch {
      // already detached
    }
    try {
      if (port.isOpen) port.close(() => {})
    } catch {
      // transport already gone
    }
  }

  _closePort(reason) {
    const port = this.port
    this.port = null
    this._notifyDown()
    if (port === null) return
    this.log.debug('serial link closed:', reason)
    this._discardPort(port)
  }

  _onClose(port) {
    if (port !== this.port) return
    this.port = null
    trace('serial/closed', 'by adapter')
    this.log.info('serial link closed')
    this._notifyDown()
  }

  _onError(error) {
    try {
      const now = Date.now()
      if (now - this.errorLoggedAt > 30000) {
        this.errorLoggedAt = now
        this.log.warn('serial error:', errorText(error))
      }
      const port = this.port
      this.port = null
      this._notifyDown()
      if (port !== null) this._discardPort(port)
    } catch {
      // an error handler must never throw
    }
  }

  _onData(chunk) {
    try {
      if (this.decoder === null) return
      this.buffer += this.decoder.write(chunk)
      let newline = this.buffer.indexOf('\n')
      while (newline >= 0) {
        const raw = this.buffer.slice(0, newline)
        this.buffer = this.buffer.slice(newline + 1)
        if (this.dropping) {
          this.dropping = false
          newline = this.buffer.indexOf('\n')
          continue
        }
        const line = raw.endsWith('\r') ? raw.slice(0, -1) : raw
        if (line.length > MAX_LINE_CHARS) {
          this.log.debug('dropped oversized device line (' + String(line.length) + ' chars)')
        } else {
          this._handleLine(line)
        }
        newline = this.buffer.indexOf('\n')
      }
      if (this.buffer.length > MAX_LINE_CHARS) {
        this.buffer = ''
        this.dropping = true
      }
    } catch (error) {
      this.log.debug('serial read failed:', errorText(error))
    }
  }

  _handleLine(line) {
    if (line.length === 0) return
    if (!line.startsWith('@H1|')) {
      this.log.debug('ignored device line:', line.slice(0, 80))
      return
    }
    let message = null
    try {
      message = JSON.parse(line.slice(4))
    } catch (error) {
      this.log.debug('dropped malformed @H1 payload:', errorText(error))
      return
    }
    if (!message || typeof message !== 'object') return
    try {
      this.onEvent(message)
    } catch (error) {
      this.log.debug('device event handler failed:', errorText(error))
    }
  }
}

/**
 * Host plugin entry point.
 * @param {object} ctx - Cordis context.
 * @param {unknown} config - validated (or partial) row config.
 * @returns {void}
 */
export function apply(ctx, config) {
  const cfg = normalizeConfig(config)
  const log = createLogger(ctx, cfg.debug)
  if (!cfg.enabled) {
    log.info('disabled by configuration; no serial link and no approval listener registered')
    return
  }
  try {
    mount(ctx, cfg, log)
  } catch (error) {
    log.error('failed to mount:', errorText(error))
  }
}

/**
 * Register every resource of the bridge on the plugin context.
 * @param {object} ctx - Cordis context.
 * @param {object} cfg - normalised config.
 * @param {object} log - plugin logger.
 * @returns {void}
 */
function mount(ctx, cfg, log) {
  const tracker = new SessionTracker()

  /** @type {SerialLink|null} */
  let link = null
  let seq = 0
  let panelAid = 0
  let nextPanelAid = 1
  /** @type {{aid: number, resolve: ((outcome: string) => void)|null, sessionId: string}|null} */
  let pending = null
  /** Resolves when the approval currently holding the panel is done with it. */
  let approvalGate = Promise.resolve()
  /** How many approvals are queued for (or holding) the panel. */
  let approvalQueue = 0
  let focusSessionId = null
  /** One line saying what the pending approval would do, '' when none. */
  let panelAsk = ''
  let muted = false
  let flushTimer = null
  let lastBody = ''
  let lastWriteAt = 0
  let disposed = false

  /**
   * The record the panel is currently showing, using the same order as
   * `buildPanelState`, so a tap on OK clears exactly what the user is looking at.
   * @returns {object|undefined} tracked session record.
   */
  const focusedRecord = () => {
    const all = [...tracker.sessions.values()]
    if (focusSessionId !== null && focusSessionId !== undefined) {
      const hit = all.find((record) => record.id === focusSessionId)
      if (hit !== undefined) return hit
    }
    const asking = all.find((record) => record.approvalId)
    if (asking !== undefined) return asking
    return all.length === 0 ? undefined : all.sort((a, b) => b.lastSeen - a.lastSeen)[0]
  }

  /** Snapshot the current panel state. @param {number} sequence frame seq. */
  const compose = (sequence) => buildPanelState({
    sessions: tracker.sessions,
    now: Date.now(),
    seq: sequence,
    aid: panelAid,
    ask: panelAsk,
    focusedId: focusSessionId,
  })

  /** Serialise the state without `seq`, for change detection. */
  const bodyOf = (payload) => {
    const copy = { ...payload }
    delete copy.seq
    return JSON.stringify(copy)
  }

  const writeNow = () => {
    if (disposed || link === null || !link.isOpen()) return
    seq += 1
    const payload = compose(seq)
    const frame = '@D1|' + JSON.stringify(payload) + '\n'
    lastBody = bodyOf(payload)
    lastWriteAt = Date.now()
    link.writeLine(frame)
    log.debug('push', frame.trim())
  }

  /**
   * Send the state now (throttled), either unconditionally (`force`: heartbeat,
   * approval changes) or only when the derived state changed.
   * @param {boolean} force - push even when the body is unchanged.
   */
  const queuePush = (force) => {
    if (disposed || link === null || !link.isOpen()) return
    if (!force && bodyOf(compose(0)) === lastBody) return
    const wait = lastWriteAt + MIN_WRITE_GAP_MS - Date.now()
    if (wait <= 0) {
      writeNow()
      return
    }
    if (flushTimer === null) {
      flushTimer = setTimeout(() => {
        flushTimer = null
        writeNow()
      }, wait)
      if (flushTimer && typeof flushTimer.unref === 'function') flushTimer.unref()
    }
  }

  /** Clear the panel-visible approval and republish `aid: 0`. */
  const clearPending = (pushNow) => {
    pending = null
    panelAid = 0
    panelAsk = ''
    focusSessionId = null
    if (pushNow) queuePush(true)
  }

  /**
   * Handle one decoded `@H1|` device event.
   * @param {object} message - parsed device event.
   */
  const handleDeviceEvent = (message) => {
    trace('dev', JSON.stringify(message).slice(0, 200))
    switch (message.ev) {
      case 'act': {
        const tapAid = Number(message.aid)
        const action = message.a
        const current = pending
        const validAction = action === 'allow' || action === 'deny'
        if (current === null || !Number.isFinite(tapAid) || tapAid !== current.aid || !validAction) {
          trace('act/dropped', 'tapAid=' + String(tapAid) + ' pendingAid=' + String(current === null ? 'none' : current.aid) + ' action=' + String(action))
          log.debug('stale panel tap dropped:', JSON.stringify(message).slice(0, 120))
          return
        }
        const resolve = current.resolve
        trace('act/accept', action + ' aid=' + String(tapAid) + ' resolve=' + typeof resolve)
        pending = null
        panelAid = 0
        focusSessionId = null
        log.info('panel decision:', action === 'allow' ? 'allowed-once' : 'rejected')
        if (typeof resolve === 'function') resolve(action === 'allow' ? 'allowed-once' : 'rejected')
        else queuePush(true)
        return
      }
      case 'mute':
        muted = message.muted === true
        log.debug('panel muted=' + String(muted))
        return
      case 'ack': {
        // The panel's OK button: clear the finished/errored turn the user is
        // looking at, otherwise DONE stays on screen forever and OK looks dead.
        //
        // `i` is the row index the device is displaying. Resolving it through
        // the same ordering the push used is what makes OK clear the session on
        // screen: the device keeps its own focus once the user taps a row, so
        // the PC's idea of "focused" can be a different session entirely.
        const index = Number(message.i)
        let record
        if (Number.isInteger(index) && index >= 0) {
          record = orderedSessions(tracker.sessions, focusSessionId).pushed[index]
        }
        let cleared = record !== undefined && record !== null && tracker.acknowledge(record.id)
        if (!cleared) {
          // Fallback for a stale index (the list reordered between the push and
          // the tap): clear whatever finished state the PC still holds.
          const fallback = focusedRecord()
          cleared = fallback !== undefined && tracker.acknowledge(fallback.id)
        }
        if (cleared) {
          log.debug('panel ack cleared', record === undefined || record === null ? 'focus' : record.id)
          queuePush(false)
        }
        return
      }
      case 'nav':
        log.debug('panel nav ignored:', String(message.v2 === undefined ? '' : message.v2))
        return
      default:
        // `tap`, `hb`, `boot`, `btn`, `tdiag` and anything newer are debug-only.
        log.debug('panel event ignored:', String(message.ev === undefined ? 'unknown' : message.ev))
        return
    }
  }

  /**
   * Approval waterfall listener: the panel gets the request first, the desktop
   * GUI only when the panel gives it back.
   *
   * DSH cannot retract a GUI prompt once it is shown. Starting the GUI answerer
   * up front therefore left a stale "allow / deny" card behind every time the
   * panel answered. The panel now holds the request for `panelHoldMs`; if it is
   * still unanswered the buttons are withdrawn and the GUI is asked instead.
   * Without a panel (no port, cable out) the GUI gets the request immediately.
   *
   * @param {object} req - ApprovalRequestEvent.
   * @param {() => Promise<string>} next - rest of the answerer chain (the GUI).
   * @returns {Promise<string>} ApprovalOutcome.
   */
  const handleApproval = async (req, next) => {
    // The request's own fields are traced once: they are what `ask` falls back
    // to, and they differ per tool, so seeing them is how the summary gets
    // tuned without guessing.
    const requestFields = req !== null && typeof req === 'object'
      ? ' tool=' + String(req.toolName)
        + ' callId=' + (req.callId === undefined || req.callId === null ? '-' : 'y')
        + ' reason=' + JSON.stringify(typeof req.reason === 'string' ? req.reason.slice(0, 60) : '')
        + ' display=' + (req.displayReason !== null && typeof req.displayReason === 'object'
          ? Object.keys(req.displayReason).join('/')
          : '-')
      : ''
    trace('approval/enter', 'link=' + String(link !== null && link.isOpen()) + ' queue=' + String(approvalQueue) + requestFields)
    if (disposed || link === null || !link.isOpen()) return next()

    if (approvalQueue >= MAX_QUEUED_APPROVALS) {
      trace('approval/overflow', 'queue=' + String(approvalQueue))
      return next()
    }

    const abortWatch = watchAbort(req ? req.signal : undefined)

    // Take a ticket: requests are shown on the panel one at a time, in arrival
    // order. Before this the second request in a row was silently delegated to
    // the GUI, which is exactly what "I can only approve one" looked like.
    const previousGate = approvalGate
    let releaseGate = () => {}
    approvalGate = new Promise((resolve) => {
      releaseGate = resolve
    })
    approvalQueue += 1
    let turnReleased = false
    /** Give the panel (and the queue) back. Idempotent. */
    const releaseTurn = () => {
      if (turnReleased) return
      turnReleased = true
      abortWatch.dispose()
      approvalQueue -= 1
      releaseGate()
      trace('approval/done', 'queue=' + String(approvalQueue))
    }

    try {
      const turn = await Promise.race([
        previousGate.then(() => 'turn'),
        abortWatch.promise.then(() => 'abort'),
      ])
      trace('approval/turn', turn)
      if (turn === 'abort') return 'cancelled'
      if (disposed || link === null || !link.isOpen()) return next()
      if (pending !== null) return next()

      const sessionId = req && req.agent && req.agent.id !== undefined ? String(req.agent.id) : ''
      if (sessionId.length > 0) {
        tracker.noteSession(sessionId)
        focusSessionId = sessionId
        queuePush(false)
      }

      const aid = nextPanelAid
      nextPanelAid += 1
      let resolvePanel = null
      const panelAnswer = new Promise((resolve) => {
        resolvePanel = resolve
      })
      // The `approval/asked` event normally already put the session in
      // `approval`; mark it here too so the pushed frame is correct even if the
      // record was recreated between that event and this listener.
      const target = sessionId.length > 0 ? tracker.noteSession(sessionId) : null
      if (target !== null) {
        target.st = 'approval'
        if (target.tool === '') target.tool = req && typeof req.toolName === 'string' ? req.toolName : ''
      }
      // Say what the decision is about: the tool call the request belongs to,
      // falling back to the request's own reason. `ask` is what the panel prints
      // on the approval screen instead of a bare tool name.
      const call = sessionId.length > 0 && req ? tracker.callFor(sessionId, req.callId) : null
      panelAsk = describeApproval(req, call)
      panelAid = aid
      pending = { aid, resolve: resolvePanel, sessionId }
      queuePush(true)
      trace('approval/claim', 'aid=' + String(aid) + ' session=' + sessionId + ' ask=' + JSON.stringify(panelAsk))
      log.debug('panel approval shown, aid=' + String(aid))

      const downWaiter = link.whenDown()
      /** @type {{who: string, outcome?: string}} */
      let verdict
      try {
        verdict = await Promise.race([
          panelAnswer.then((outcome) => ({ who: 'panel', outcome })),
          abortWatch.promise.then(() => ({ who: 'abort' })),
          downWaiter.promise.then(() => ({ who: 'down' })),
          delay(cfg.panelHoldMs).then(() => ({ who: 'hold' })),
        ])
      } finally {
        if (link !== null) link.releaseWaiter(downWaiter)
        // Withdraw the buttons before the GUI takes over, so the two are never
        // live at the same time.
        clearPending(true)
      }
      trace('approval/winner', verdict.who + (verdict.outcome === undefined ? '' : ' ' + String(verdict.outcome)))
      if (verdict.who === 'panel') return verdict.outcome
      if (verdict.who === 'abort') {
        log.info('approval request cancelled while the panel was waiting')
        return 'cancelled'
      }

      // The panel had its turn. Free it, then let the desktop GUI decide.
      releaseTurn()
      if (verdict.who === 'down') {
        log.info('serial link dropped while the panel was waiting; delegating to the desktop GUI')
      } else {
        log.info('panel held the approval for ' + String(Math.round(cfg.panelHoldMs / 1000)) + ' s without a tap; handing it to the desktop GUI')
      }
      return next()
    } catch (error) {
      log.warn('approval handling failed:', errorText(error))
      return 'unavailable'
    } finally {
      releaseTurn()
    }
  }

  const onSessionEvent = (session, event) => {
    try {
      // No Session is created by this plugin, so there is no self-work to filter.
      tracker.onEvent(session, event)
      queuePush(false)
    } catch (error) {
      log.debug('session event handling failed:', errorText(error))
    }
  }

  const onSessionRemoved = (id) => {
    try {
      tracker.onRemoved(id)
      queuePush(false)
    } catch (error) {
      log.debug('session removal handling failed:', errorText(error))
    }
  }

  ctx.effect(() => {
    const offSession = ctx.on('session/event', onSessionEvent)
    const offRemoved = ctx.on('api-session/removed', onSessionRemoved)
    return () => {
      try {
        if (typeof offSession === 'function') offSession()
      } catch {
        // already removed
      }
      try {
        if (typeof offRemoved === 'function') offRemoved()
      } catch {
        // already removed
      }
    }
  }, PACKAGE + ': session tracking')

  ctx.effect(() => {
    const instance = new SerialLink({
      config: cfg,
      log,
      onEvent: handleDeviceEvent,
      onOpen: () => queuePush(true),
    })
    link = instance
    instance.start()
    return () => {
      link = null
      instance.stop()
    }
  }, PACKAGE + ': serial link')

  ctx.effect(() => {
    const timer = setInterval(() => {
      queuePush(true)
    }, HEARTBEAT_MS)
    if (timer && typeof timer.unref === 'function') timer.unref()
    return () => clearInterval(timer)
  }, PACKAGE + ': heartbeat')

  ctx.effect(() => ctx.on('approval/request', handleApproval, { prepend: true }),
    PACKAGE + ': approval answerer')

  // Registered last so it disposes first: later pushes during teardown see `disposed`.
  ctx.effect(() => () => {
    disposed = true
    if (flushTimer !== null) {
      clearTimeout(flushTimer)
      flushTimer = null
    }
    if (pending !== null && typeof pending.resolve === 'function') {
      try {
        pending.resolve('cancelled')
      } catch {
        // already settled
      }
    }
    pending = null
    panelAid = 0
  }, PACKAGE + ': dispose')

  log.info('panel bridge ready (protocol v2,', cfg.port.length > 0 ? 'port ' + cfg.port : 'auto-detect', ', baud', String(cfg.baudRate) + ')')

  /**
   * Test seam. `apply` ignores this value; the offline tests (`test/`) use it to
   * drive the real handlers with a stand-in port, so the approval handshake is
   * exercised without a physical panel.
   * @internal
   */
  return {
    tracker,
    handleDeviceEvent,
    handleApproval,
    compose,
    get link() {
      return link
    },
    set link(value) {
      link = value
    },
    get pending() {
      return pending
    },
    get aid() {
      return panelAid
    },
    get focus() {
      return focusSessionId
    },
    get muted() {
      return muted
    },
    get queue() {
      return approvalQueue
    },
  }
}

/**
 * Test seam: pure helpers exposed so an offline harness can verify the line
 * codec without a physical panel. Not part of the plugin contract.
 * @internal
 */
export const __internals = {
  SerialLink,
  normalizeConfig,
  watchAbort,
  mount,
  trace,
  /** Trace file the process writes, for the harness to assert on. */
  tracePath: TRACE_PATH,
}
