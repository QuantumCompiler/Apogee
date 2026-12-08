// The browser UI's decisions (3d): alive is a heartbeat at most 30 s old;
// the link is made from the port and the token; the server is started for
// the binary's own channel when it says release or dev (the server checks
// it, so dev never drives production); the page runs everywhere but
// Windows, and Open only where an opener is.
import { expect, test } from 'claude-code/testing'

import type { FoundBinary } from '../../../src/business/client/client'
import { canOpen, channelFor, hasBrowserUi, isAlive, urlOf } from '../../../src/business/web/web'
import { apogee } from '../../support/apogee'
import { BIN, DEV_VERSION, START, machine } from '../../support/machine'
import type { Machine } from '../../support/machine'
import { HOMEBREW, mainPy, python, serverRuns } from '../../support/web'

const BINARY: FoundBinary = { kind: 'found', path: `${BIN}/apogee`, source: 'release', version: '0.2.4', versionLine: 'apogee 0.2.4', skipped: [] }

test('alive is a heartbeat at most 30 s old, to the millisecond; a stamp that is no time is not alive', () => {
  const beat = Date.parse('2026-12-08T10:00:00Z')

  expect(isAlive('2026-12-08T10:00:00Z', beat + 30_000)).toBe(true)
  expect(isAlive('2026-12-08T10:00:00Z', beat + 30_001)).toBe(false)
  expect(isAlive('', beat)).toBe(false)
})

test('the link is /open on 127.0.0.1 at the port, with the token', () => {
  expect(urlOf({ port: 49843, token: 'k3Vb0n1-QxTz_R8y' })).toBe('http://127.0.0.1:49843/open?token=k3Vb0n1-QxTz_R8y')
})

test("the channel is the binary's own when it says release or dev, else the option's", () => {
  expect(channelFor({ ...BINARY, channel: 'dev' }, { channel: 'release' })).toBe('dev')
  expect(channelFor({ ...BINARY, channel: 'release' }, { channel: 'dev' })).toBe('release')
  expect(channelFor({ ...BINARY, channel: 'test' }, { channel: 'release' })).toBe('release')
  expect(channelFor(BINARY, { channel: 'dev' })).toBe('dev')
})

test('the page runs everywhere but Windows; Open only on macOS and Linux', () => {
  expect(['macos', 'linux', 'wsl', 'unknown', 'windows'].map(one => hasBrowserUi(one as 'macos'))).toEqual([true, true, true, true, false])
  expect(['macos', 'linux', 'wsl', 'unknown', 'windows'].map(one => canOpen(one as 'macos'))).toEqual([true, true, false, false, false])
})

test('a dev binary the release channel found is started as dev, the binary discovery found', async ($, on) => {
  const dev = `${BIN}/apogee-dev`
  let made: Machine
  made = machine(on, { [dev]: { stdout: DEV_VERSION } }, undefined, { programs: { [HOMEBREW]: python('3.14.5', mainPy(() => made)), '/usr/bin/open': () => ({}) } })
  await $.session.start(START)

  await apogee($, 'web')

  expect(serverRuns(made)[0]?.slice(0, 5)).toEqual(['start', '--binary', dev, '--channel', 'dev'])
})
