// `web.json` (3a's state file) read tolerantly (3d): the recorded shape
// reads whole, an unknown field is ignored, a missing one said; a file of
// another shape, or without a port and token, is no state the mod can use.
import { expect, test } from 'claude-code/testing'

import { decodeWebState } from '../../../src/data/documents/web'
import { PORT, RELEASE_BINARY, TOKEN, webJson } from '../../support/web'

const RECORDED = webJson({ startedAt: '2026-12-08T10:28:20Z', heartbeatAt: '2026-12-08T10:28:30Z', tabs: 1 })

test('the recorded state file reads whole', () => {
  expect(decodeWebState(RECORDED)).toEqual({
    kind: 'read',
    missing: [],
    value: {
      port: PORT,
      token: TOKEN,
      pid: 99301,
      binary: { path: RELEASE_BINARY, channel: 'release', version: 'apogee 0.1.9 (7072bdf, 2026-10-19, macos-arm64)' },
      python: { path: '/Applications/Xcode.app/Contents/Developer/usr/bin/python3', version: '3.9.6' },
      startedAt: '2026-12-08T10:28:20Z',
      heartbeatAt: '2026-12-08T10:28:30Z',
      tabs: 1,
      jobs: 0,
      idleStopSeconds: 1800,
    },
  })
})

test('an unknown field is ignored, and a missing heartbeat is said', () => {
  const fields = JSON.parse(RECORDED) as Record<string, unknown>
  delete fields.heartbeat_at
  const decoded = decodeWebState(JSON.stringify({ ...fields, later: { what: 'a field 3a does not write yet' } }))

  expect(decoded.kind).toBe('read')
  if (decoded.kind !== 'read') return
  expect(decoded.missing).toEqual(['heartbeat_at'])
  expect(decoded.value.heartbeatAt).toBe('')
})

test('another shape, no shape, no token, or no JSON object is no state', () => {
  const fields = JSON.parse(RECORDED) as Record<string, unknown>
  const { token: _, ...tokenless } = fields
  const { shape: __, ...shapeless } = fields

  expect(decodeWebState(JSON.stringify({ ...fields, shape: 'web-2' }))).toEqual({ kind: 'unreadable', reason: 'its shape is web-2, not web-1' })
  expect(decodeWebState(JSON.stringify(shapeless))).toEqual({ kind: 'unreadable', reason: 'it says no shape' })
  expect(decodeWebState(JSON.stringify(tokenless))).toEqual({ kind: 'unreadable', reason: 'it lacked token' })
  expect(decodeWebState('[1]').kind).toBe('unreadable')
  expect(decodeWebState('').kind).toBe('unreadable')
})
