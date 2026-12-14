/**
 * Line-codec tests for the USB-serial half of the plugin.
 *
 * `SerialLink` is exercised with a stand-in port: no `serialport` binding and no
 * physical panel, so these run while the real plugin is live on COM6.
 */

import test from 'node:test'
import assert from 'node:assert/strict'
import { StringDecoder } from 'node:string_decoder'

import { useTempTrace, quietLog } from './helpers.mjs'

useTempTrace()
const { __internals } = await import('../index.js')

const { SerialLink, normalizeConfig } = __internals

/** One link whose frames are collected in `seen` (never started). */
function makeLink() {
  const seen = []
  const opened = []
  const link = new SerialLink({
    config: normalizeConfig({ pauseFile: '' }),
    log: quietLog(),
    onEvent: (message) => seen.push(message),
    onOpen: () => opened.push(true),
  })
  return { link, seen, opened }
}

test('one @H1 frame becomes one event object', () => {
  const { link, seen } = makeLink()
  assert.equal(link.isOpen(), false)
  link.decoder = new StringDecoder('utf8')
  link._onData(Buffer.from('@H1|{"v":1,"ev":"hb","up":12}\n'))
  assert.deepEqual(seen, [{ v: 1, ev: 'hb', up: 12 }])
})

test('CRLF and split chunks reassemble into one frame', () => {
  const { link, seen } = makeLink()
  link.decoder = new StringDecoder('utf8')
  link._onData(Buffer.from('@H1|{"ev":"ta'))
  link._onData(Buffer.from('p","x":10,"y":20}\r\n'))
  assert.deepEqual(seen, [{ ev: 'tap', x: 10, y: 20 }])
})

test('two frames in one chunk are both delivered, in order', () => {
  const { link, seen } = makeLink()
  link.decoder = new StringDecoder('utf8')
  link._onData(Buffer.from('@H1|{"ev":"a"}\n@H1|{"ev":"b"}\n'))
  assert.deepEqual(seen.map((message) => message.ev), ['a', 'b'])
})

test('debug log lines from the device are ignored, not parsed', () => {
  const { link, seen } = makeLink()
  link.decoder = new StringDecoder('utf8')
  link._onData(Buffer.from('I (1234) main: status panel booting\n'))
  link._onData(Buffer.from('@L1|W|something\n'))
  link._onData(Buffer.from('@H1|{"ev":"hb"}\n'))
  assert.deepEqual(seen, [{ ev: 'hb' }])
})

test('malformed or non-object payloads are dropped without throwing', () => {
  const { link, seen } = makeLink()
  link.decoder = new StringDecoder('utf8')
  assert.doesNotThrow(() => {
    link._onData(Buffer.from('@H1|{not json}\n'))
    link._onData(Buffer.from('@H1|123\n'))
    link._onData(Buffer.from('@H1|null\n'))
    link._onData(Buffer.from('\n'))
    link._onData(Buffer.from('@H1|{"ev":"ok"}\n'))
  })
  assert.deepEqual(seen, [{ ev: 'ok' }], 'only the valid frame arrives')
})

test('an oversized line is dropped and the next frame still arrives', () => {
  const { link, seen } = makeLink()
  link.decoder = new StringDecoder('utf8')
  const huge = '@H1|' + 'x'.repeat(2000)
  link._onData(Buffer.from(huge + '\n'))
  link._onData(Buffer.from('@H1|{"ev":"after"}\n'))
  assert.deepEqual(seen, [{ ev: 'after' }])
})

test('a runaway unterminated line resyncs on the next newline', () => {
  const { link, seen } = makeLink()
  link.decoder = new StringDecoder('utf8')
  link._onData(Buffer.from('y'.repeat(1500)))
  assert.equal(link.dropping, true, 'buffer cap tripped')
  link._onData(Buffer.from('tail-of-the-broken-line\n@H1|{"ev":"resync"}\n'))
  assert.deepEqual(seen, [{ ev: 'resync' }])
  assert.equal(link.dropping, false)
})

test('writes only when the port is open, and report failure honestly', () => {
  const { link } = makeLink()
  assert.equal(link.writeLine('@D1|{}\n'), false, 'closed link refuses the write')

  const frames = []
  link.port = {
    isOpen: true,
    write(line, done) {
      frames.push(line)
      if (typeof done === 'function') done(null)
      return true
    },
  }
  assert.equal(link.writeLine('@D1|{"a":1}\n'), true)
  assert.deepEqual(frames, ['@D1|{"a":1}\n'])
})

test('a write error closes the link instead of throwing', () => {
  const { link } = makeLink()
  link.port = {
    isOpen: true,
    write(line, done) {
      done(new Error('USB gone'))
      return true
    },
    close(done) {
      if (typeof done === 'function') done()
    },
    removeAllListeners() {},
  }
  assert.doesNotThrow(() => link.writeLine('@D1|{}\n'))
  assert.equal(link.isOpen(), false, 'the broken port is discarded')
})

test('whenDown resolves at once while closed, and on a drop while open', async () => {
  const { link } = makeLink()
  const closedWaiter = link.whenDown()
  assert.equal(link.downWaiters.size, 0, 'a closed link has nothing to wait for')
  await closedWaiter.promise

  link.port = { isOpen: true, write() {}, removeAllListeners() {} }
  const openWaiter = link.whenDown()
  assert.equal(link.downWaiters.size, 1)
  link._notifyDown()
  await openWaiter.promise
  assert.equal(link.downWaiters.size, 0, 'a drop releases and forgets its waiters')

  const abandoned = link.whenDown()
  assert.equal(link.downWaiters.size, 1, 'an open link parks the waiter')
  link.releaseWaiter(abandoned)
  assert.equal(link.downWaiters.size, 0, 'a finished race cannot leak a waiter')
  link.releaseWaiter(null)
})
