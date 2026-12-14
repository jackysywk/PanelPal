/**
 * Shared fixtures for the offline plugin tests.
 *
 * Everything here stands in for the Host: a Cordis-like `ctx`, a quiet logger, a
 * fake serial port, and a temp trace file. No part of this module touches the
 * real `serialport` binding, so the tests can run while the panel plugin is
 * live on COM6.
 */

import { mkdtempSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { StringDecoder } from 'node:string_decoder'

/**
 * The trace file is resolved when `index.js` first loads, so point it at a temp
 * directory before importing the plugin.
 * @returns {string} path handed to `DSH_PANEL_TRACE`.
 */
export function useTempTrace() {
  const dir = mkdtempSync(join(tmpdir(), 'dsh-panel-trace-'))
  const path = join(dir, 'trace.log')
  process.env.DSH_PANEL_TRACE = path
  return path
}

/** @returns {void} after `ms` milliseconds. */
export function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms))
}

/** Logger that swallows everything (the tests assert on frames, not on logs). */
export function quietLog() {
  return { info() {}, warn() {}, error() {}, debug() {} }
}

/**
 * Minimal Cordis context: `effect` runs its callback immediately (like the real
 * context) and keeps every disposer, `on` records listeners and returns an off
 * switch.
 * @returns {object} fake host context.
 */
export function fakeCtx() {
  /** @type {Array<() => void>} */
  const cleanups = []
  /** @type {Map<string, Function[]>} */
  const listeners = new Map()

  return {
    logger: quietLog(),
    effect(fn) {
      const out = fn()
      const dispose = typeof out === 'function'
        ? out
        : out && typeof out.dispose === 'function'
          ? () => out.dispose()
          : null
      if (dispose !== null) cleanups.push(dispose)
      return out
    },
    on(event, fn) {
      const list = listeners.get(event) ?? []
      list.push(fn)
      listeners.set(event, list)
      return () => {
        const current = listeners.get(event) ?? []
        const index = current.indexOf(fn)
        if (index >= 0) current.splice(index, 1)
      }
    },
    /** Call every registered listener of `event` in order. */
    emit(event, ...args) {
      for (const fn of [...(listeners.get(event) ?? [])]) fn(...args)
    },
    /** Run the collected disposers, newest first (Cordis order). */
    disposeAll() {
      while (cleanups.length > 0) {
        const dispose = cleanups.pop()
        try {
          dispose()
        } catch {
          // a torn-down fake context has nothing left to clean
        }
      }
    },
  }
}

/**
 * Attach a stand-in port so the link counts as open without touching hardware.
 * @param {object} link - SerialLink instance.
 * @returns {{frames: string[], isOpen: boolean, write: Function, close: Function, on: Function, removeAllListeners: Function}} fake port.
 */
export function attachFakePort(link) {
  const frames = []
  const port = {
    frames,
    isOpen: true,
    write(line, done) {
      frames.push(String(line))
      if (typeof done === 'function') done(null)
      return true
    },
    close(done) {
      port.isOpen = false
      if (typeof done === 'function') done()
    },
    on() {},
    removeAllListeners() {},
  }
  link.port = port
  link.decoder = new StringDecoder('utf8')
  link.buffer = ''
  link.dropping = false
  return port
}

/**
 * Feed one device event into the link's line codec, exactly as the port would.
 * @param {object} link - SerialLink instance.
 * @param {object|string} message - event object, or a raw line.
 * @param {boolean} [withPrefix] - whether to prepend `@H1|` (ignored for raw lines).
 * @returns {void}
 */
export function feed(link, message, withPrefix = true) {
  const line = typeof message === 'string'
    ? message
    : (withPrefix ? '@H1|' : '') + JSON.stringify(message)
  link._onData(Buffer.from(line + '\n'))
}

/**
 * Every `@D1|` frame the fake port saw, parsed back into payloads.
 * @param {{frames: string[]}} port - fake port.
 * @returns {object[]} decoded payloads in write order.
 */
export function framesOf(port) {
  return port.frames.map((frame) => {
    if (!frame.startsWith('@D1|')) throw new Error('unexpected frame: ' + frame.slice(0, 40))
    return JSON.parse(frame.slice(4))
  })
}
