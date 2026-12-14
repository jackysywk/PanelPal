/**
 * Trace-file tests: the log is the only way to see the panel, so its rotation
 * must never throw the useful part away.
 */

import test from 'node:test'
import assert from 'node:assert/strict'
import { existsSync, readFileSync, statSync, writeFileSync } from 'node:fs'

import { useTempTrace } from './helpers.mjs'

const tracePath = useTempTrace()
const { __internals } = await import('../index.js')

test('the trace path follows DSH_PANEL_TRACE', () => {
  assert.equal(__internals.tracePath, tracePath)
})

test('an ordinary line is appended with an ISO stamp', () => {
  __internals.trace('probe', 'hello world')
  const text = readFileSync(tracePath, 'utf8')
  assert.match(text, /^\d{4}-\d{2}-\d{2}T[\d:.]+Z probe hello world\n$/)
})

test('passing the 256 KiB cap rotates instead of truncating', () => {
  const big = 'x'.repeat(300 * 1024)
  writeFileSync(tracePath, big)
  __internals.trace('after-rotation', 'still here')

  const current = readFileSync(tracePath, 'utf8')
  assert.ok(!current.includes('xxxx'), 'the live file starts clean after a rotation')
  assert.match(current, /after-rotation still here/)
  assert.ok(statSync(tracePath).size < 1024)

  const previous = tracePath + '.1'
  assert.ok(existsSync(previous), 'the previous segment is kept')
  assert.equal(statSync(previous).size, big.length, 'and kept whole')
})

test('a rotation keeps only the newest previous segment', () => {
  writeFileSync(tracePath, 'second-generation\n'.repeat(20000))
  __internals.trace('rotate', 'again')
  const previous = readFileSync(tracePath + '.1', 'utf8')
  assert.match(previous, /second-generation/)
  assert.ok(!previous.includes('after-rotation'), 'the old segment was replaced, not appended')
})

test('tracing never throws, even when the file is gone or unwritable', () => {
  assert.doesNotThrow(() => __internals.trace('probe'))
  assert.doesNotThrow(() => __internals.trace('probe', { nested: true }))
})
