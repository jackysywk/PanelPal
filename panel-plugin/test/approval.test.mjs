/**
 * End-to-end approval tests for the Host plugin.
 *
 * The whole waterfall runs for real — grace period, panel claim, tap handling,
 * queueing — with a stand-in port and a stand-in Host context. This is the
 * offline regression test for the three bugs that showed up on the physical
 * panel: taps being ignored, only the first of two approvals reaching the
 * panel, and the OK button doing nothing.
 */

import test from 'node:test'
import assert from 'node:assert/strict'
import { mkdtempSync, writeFileSync, readFileSync } from 'node:fs'
import { join } from 'node:path'
import { tmpdir } from 'node:os'

import { useTempTrace, attachFakePort, fakeCtx, feed, framesOf, quietLog, sleep } from './helpers.mjs'

const tracePath = useTempTrace()
const { __internals } = await import('../index.js')
const { mount, normalizeConfig } = __internals
const { orderedSessions } = await import('../state.js')

/**
 * Boot one plugin instance on a fake port.
 *
 * The pause file exists for the whole test, so the reconnect loop can never
 * reach the physical COM port (the live plugin owns it), and the maintenance
 * tick is then switched off so the stand-in port stays attached.
 * @param {{panelHoldMs?: number}} [overrides] - config tweaks (the hold is
 * shortened in the hand-back tests so they do not take 30 s).
 * @returns {{ctx: object, handle: object, port: object}} wired instance.
 */
function boot(overrides = {}) {
  const pauseFile = join(mkdtempSync(join(tmpdir(), 'dsh-panel-pause-')), '.bridge-pause')
  writeFileSync(pauseFile, '')
  const ctx = fakeCtx()
  const handle = mount(ctx, normalizeConfig({ pauseFile, panelHoldMs: 5000, ...overrides }), quietLog())
  if (handle.link !== null && handle.link.tickTimer !== null) {
    clearInterval(handle.link.tickTimer)
    handle.link.tickTimer = null
  }
  const port = attachFakePort(handle.link)
  return { ctx, handle, port }
}

/** An answerer chain that never answers (the desktop GUI stays silent). */
function silentGui() {
  return () => new Promise(() => {})
}

test('a panel ALLOW turns into a real allowed-once outcome', { timeout: 30000 }, async (t) => {
  const { ctx, handle, port } = boot()
  t.after(() => ctx.disposeAll())

  const answer = handle.handleApproval({ agent: { id: 'session-a' }, toolName: 'run_code' }, silentGui())
  await sleep(2400) // the GUI's 2 s grace period plus slack

  assert.equal(handle.aid, 1, 'the panel claimed the request after the grace period')
  assert.equal(handle.pending && handle.pending.aid, 1)

  const shown = framesOf(port).filter((payload) => payload.aid === 1)
  assert.ok(shown.length > 0, 'a frame asked the panel for a decision')
  assert.equal(shown[0].st, 'approval')
  assert.equal(shown[0].tool, 'run_code')
  assert.match(shown[0].s0, /^a\|/)

  feed(handle.link, { v: 2, ev: 'act', a: 'allow', aid: 1, i: 0 })
  assert.equal(await answer, 'allowed-once')
  assert.equal(handle.pending, null, 'the request stops being pending')
  assert.equal(handle.aid, 0)

  await sleep(200)
  const frames = framesOf(port)
  assert.equal(frames[frames.length - 1].aid, 0, 'the buttons go away again')
  assert.match(readFileSync(tracePath, 'utf8'), /approval\/claim aid=1/)
})

test('a panel DENY resolves as rejected', { timeout: 30000 }, async (t) => {
  const { ctx, handle } = boot()
  t.after(() => ctx.disposeAll())
  const answer = handle.handleApproval({ agent: { id: 'session-b' }, toolName: 'pwsh' }, silentGui())
  await sleep(2400)
  feed(handle.link, { v: 2, ev: 'act', a: 'deny', aid: 1, i: 0 })
  assert.equal(await answer, 'rejected')
})

test('stale or malformed taps never decide anything', { timeout: 30000 }, async (t) => {
  const { ctx, handle } = boot()
  t.after(() => ctx.disposeAll())

  const answer = handle.handleApproval({ agent: { id: 'session-c' }, toolName: 'edit' }, silentGui())
  await sleep(2400)

  feed(handle.link, { v: 2, ev: 'act', a: 'allow', aid: 999, i: 0 }) // wrong id
  feed(handle.link, { v: 2, ev: 'act', a: 'maybe', aid: 1, i: 0 }) // unknown verb
  feed(handle.link, { v: 2, ev: 'act', a: 'allow', i: 0 }) // no id at all
  await sleep(150)

  const stillPending = await Promise.race([
    answer.then(() => 'settled'),
    sleep(100).then(() => 'pending'),
  ])
  assert.equal(stillPending, 'pending', 'bad taps are ignored')
  assert.equal(handle.pending && handle.pending.aid, 1)

  feed(handle.link, { v: 2, ev: 'act', a: 'allow', aid: 1, i: 0 })
  assert.equal(await answer, 'allowed-once')
})

test('the panel holds the request, then hands it to the desktop GUI', { timeout: 30000 }, async (t) => {
  const { ctx, handle, port } = boot({ panelHoldMs: 300 })
  t.after(() => ctx.disposeAll())

  let guiAsked = 0
  const answer = handle.handleApproval({ agent: { id: 'session-d' }, toolName: 'read' }, () => {
    guiAsked += 1
    return Promise.resolve('allowed-once')
  })
  await sleep(100)
  assert.equal(guiAsked, 0, 'the GUI is not asked while the panel holds the request')
  assert.equal(handle.aid, 1, 'the panel has it')

  // The hold timer is unref'd (it must never keep the Host alive), so keep the
  // event loop busy with a ref'd sleep while waiting for it.
  const outcome = await Promise.race([answer, sleep(3000).then(() => 'still-pending')])
  assert.equal(outcome, 'allowed-once')
  assert.equal(guiAsked, 1, 'the GUI got it once the panel gave up')
  assert.equal(handle.aid, 0)
  await sleep(150)
  const frames = framesOf(port)
  assert.equal(frames[frames.length - 1].aid, 0, 'the panel buttons were withdrawn before the GUI prompt')
})

test('with no panel attached the desktop GUI is asked immediately', { timeout: 30000 }, async (t) => {
  const { ctx, handle } = boot()
  t.after(() => ctx.disposeAll())

  handle.link.port = null // cable out
  let guiAsked = 0
  const answer = handle.handleApproval({ agent: { id: 'session-np' }, toolName: 'read' }, () => {
    guiAsked += 1
    return Promise.resolve('rejected')
  })
  assert.equal(guiAsked, 1, 'no panel means no waiting')
  assert.equal(await answer, 'rejected')
})

test('a cancelled request resolves as cancelled, not as a decision', { timeout: 30000 }, async (t) => {
  const { ctx, handle } = boot()
  t.after(() => ctx.disposeAll())
  const controller = new AbortController()
  const answer = handle.handleApproval({ agent: { id: 'session-e' }, signal: controller.signal }, silentGui())
  controller.abort()
  assert.equal(await answer, 'cancelled')
  assert.equal(handle.aid, 0)
})

test('two approvals in a row both reach the panel, one after the other', { timeout: 40000 }, async (t) => {
  const { ctx, handle, port } = boot()
  t.after(() => ctx.disposeAll())

  const first = handle.handleApproval({ agent: { id: 'session-f' }, toolName: 'run_code' }, silentGui())
  const second = handle.handleApproval({ agent: { id: 'session-g' }, toolName: 'pwsh' }, silentGui())
  assert.equal(handle.queue >= 1, true, 'the second request queued behind the first')

  await sleep(2400)
  assert.equal(handle.aid, 1, 'only one approval is on the panel at a time')
  feed(handle.link, { v: 2, ev: 'act', a: 'allow', aid: 1, i: 0 })
  assert.equal(await first, 'allowed-once')

  await sleep(2600)
  assert.equal(handle.aid, 2, 'the queued request got its turn')
  assert.equal(handle.pending && handle.pending.aid, 2)
  const aidFrames = framesOf(port).filter((payload) => payload.aid > 0).map((payload) => payload.aid)
  assert.deepEqual([...new Set(aidFrames)], [1, 2])

  feed(handle.link, { v: 2, ev: 'act', a: 'deny', aid: 2, i: 0 })
  assert.equal(await second, 'rejected')
  assert.equal(handle.aid, 0)
})

test('the OK button clears the DONE the user is looking at', async (t) => {
  const { ctx, handle, port } = boot()
  t.after(() => ctx.disposeAll())

  ctx.emit('session/event', { id: 'session-h', header: { cwd: 'C:\\work\\demo' } }, { type: 'turn/start' })
  ctx.emit('session/event', { id: 'session-h' }, { type: 'turn/end', data: { reason: { kind: 'completed' } } })
  assert.equal(handle.tracker.sessions.get('session-h').st, 'done')
  await sleep(150) // let the 60 ms write throttle flush
  assert.ok(framesOf(port).some((payload) => payload.st === 'done'), 'the panel showed DONE')

  feed(handle.link, { v: 1, ev: 'ack' })
  assert.equal(handle.tracker.sessions.get('session-h').st, 'idle')
  await sleep(200)
  const frames = framesOf(port)
  assert.equal(frames[frames.length - 1].st, 'idle', 'and the panel follows the tap')
})

test('mute, nav and duplicate heartbeats are absorbed quietly', async (t) => {
  const { ctx, handle } = boot()
  t.after(() => ctx.disposeAll())
  assert.doesNotThrow(() => {
    feed(handle.link, { v: 2, ev: 'mute', muted: true })
    feed(handle.link, { v: 2, ev: 'nav', v2: 'home' })
    feed(handle.link, { v: 2, ev: 'nav', v2: 'detail', i: 2 })
    feed(handle.link, { v: 1, ev: 'hb', up: 10 })
    feed(handle.link, { v: 1, ev: 'tap', x: 57, y: 179 })
    feed(handle.link, { v: 1, ev: 'boot', touch: '0x5D' })
  })
  assert.equal(handle.muted, true)
})

test('OK clears the row the panel shows, not the PC focus', async (t) => {
  const { ctx, handle } = boot()
  t.after(() => ctx.disposeAll())

  // Two sessions, deliberately out of focus order: the one that finished is not
  // the PC's focus (working sorts first), which is exactly the state that made
  // OK look dead on the physical panel.
  ctx.emit('session/event', { id: 'work', header: { cwd: 'C:\\w\\alpha' } }, { type: 'turn/start' })
  ctx.emit('session/event', { id: 'finished', header: { cwd: 'C:\\w\\beta' } }, { type: 'turn/start' })
  ctx.emit('session/event', { id: 'finished' }, { type: 'turn/end', data: { reason: { kind: 'completed' } } })

  const { pushed } = orderedSessions(handle.tracker.sessions, null)
  const row = pushed.findIndex((record) => record.id === 'finished')
  assert.equal(row, 1, 'the finished session is the second row')
  assert.equal(handle.tracker.sessions.get('work').st, 'working')

  feed(handle.link, { v: 2, ev: 'ack', i: row })
  assert.equal(handle.tracker.sessions.get('finished').st, 'idle', 'the row on screen cleared')
  assert.equal(handle.tracker.sessions.get('work').st, 'working', 'the other session is untouched')
})

test('an ack without an index still clears the finished turn', async (t) => {
  const { ctx, handle } = boot()
  t.after(() => ctx.disposeAll())
  ctx.emit('session/event', { id: 'solo', header: { cwd: 'C:\\w\\solo' } }, { type: 'turn/start' })
  ctx.emit('session/event', { id: 'solo' }, { type: 'turn/end', data: { reason: { kind: 'completed' } } })
  feed(handle.link, { v: 1, ev: 'ack' })
  assert.equal(handle.tracker.sessions.get('solo').st, 'idle')
})

test('a stale ack index falls back to the finished turn the PC still holds', async (t) => {
  const { ctx, handle } = boot()
  t.after(() => ctx.disposeAll())
  ctx.emit('session/event', { id: 'gone', header: { cwd: 'C:\\w\\gone' } }, { type: 'turn/start' })
  ctx.emit('session/event', { id: 'gone' }, { type: 'turn/end', data: { reason: { kind: 'failed' } } })
  feed(handle.link, { v: 2, ev: 'ack', i: 9 })
  assert.equal(handle.tracker.sessions.get('gone').st, 'idle')
})

test('the approval screen says what it is about', { timeout: 30000 }, async (t) => {
  const { ctx, handle, port } = boot()
  t.after(() => ctx.disposeAll())

  ctx.emit('session/event', { id: 'session-ask', header: { cwd: 'C:\\w\\ask' } }, { type: 'turn/start' })
  ctx.emit('session/event', { id: 'session-ask' }, {
    type: 'tool/call',
    data: { callId: 'call-1', name: 'pwsh', arguments: '{"command":"pio run -t upload"}' },
  })

  const answer = handle.handleApproval(
    { agent: { id: 'session-ask' }, toolName: 'pwsh', callId: 'call-1' },
    silentGui(),
  )
  await sleep(2400)

  const shown = framesOf(port).filter((payload) => payload.aid > 0)
  assert.ok(shown.length > 0, 'the panel was asked for a decision')
  assert.equal(shown[0].ask, 'pwsh: pio run -t upload', 'and it says what it is for')
  assert.match(readFileSync(tracePath, 'utf8'), /approval\/claim aid=\d+ session=session-ask ask="pwsh: pio run -t upload"/)

  feed(handle.link, { v: 2, ev: 'act', a: 'deny', aid: shown[0].aid, i: 0 })
  assert.equal(await answer, 'rejected')
  await sleep(200)
  const frames = framesOf(port)
  assert.equal(frames[frames.length - 1].ask, '', 'the description is cleared with the approval')
})
