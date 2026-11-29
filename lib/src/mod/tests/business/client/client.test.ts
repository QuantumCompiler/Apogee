// The Apogee client's reads: a document is read whatever the exit status (the
// check exits 1 on a failure and still prints its report), and a run that
// answers none says why, from its stderr or from what it printed.
import { expect, test } from 'claude-code/testing'

import { isOlderBinary } from '../../../src/business/client/client'
import { apogee, scripted } from '../../support/apogee'
import { BIN, RELEASE_VERSION, START, machine } from '../../support/machine'

const FOUND = { [`${BIN}/apogee`]: { stdout: RELEASE_VERSION } }

test('a document printed with a non-zero exit is read all the same', async ($, on) => {
  machine(on, FOUND, undefined, {
    script: scripted({ 'check --output-format json': { exitCode: 1, stdout: '{"rows":[{"section":"Config","name":"x","status":"fail","detail":"broken"}],"ok":false,"failures":1,"warnings":0}\n' } }),
  })
  await $.session.start(START)

  expect((await apogee($, 'check')).text).toStartWith('apogee check: 1 failure, 0 warnings')
})

test('a run that exits 0 with no document says what it printed instead', async ($, on) => {
  machine(on, FOUND, undefined, { script: scripted({ 'train status --output-format json': { stdout: 'No training runs yet.\n' } }) })
  await $.session.start(START)

  expect((await apogee($, 'train status')).text).toBe(
    `${BIN}/apogee train status --output-format json answered no document: not a JSON document: "No training runs yet."`,
  )
})

test('a run that exits non-zero with no document and nothing on stderr says its status alone', async ($, on) => {
  machine(on, FOUND, undefined, { script: scripted({ 'models list --output-format json': { exitCode: 2 } }) })
  await $.session.start(START)

  expect((await apogee($, 'models')).text).toBe(`${BIN}/apogee models list --output-format json answered no document: exited with status 2`)
})

test("a read the binary's own parser refused (exit status 106 or 109, no document) is a binary older than the read", () => {
  for (const exitCode of [106, 109]) {
    expect([exitCode, isOlderBinary({ kind: 'failed', stage: 'document', reason: `exited with status ${exitCode}`, exitCode })]).toEqual([exitCode, true])
  }
  for (const exitCode of [1, 2, 105, 110]) {
    expect([exitCode, isOlderBinary({ kind: 'failed', stage: 'document', reason: `exited with status ${exitCode}`, exitCode })]).toEqual([exitCode, false])
  }
  expect(isOlderBinary({ kind: 'failed', stage: 'document', reason: 'not a JSON document: "x"' })).toBe(false)
  expect(isOlderBinary({ kind: 'failed', stage: 'run', reason: 'timed out after 30000 ms' })).toBe(false)
  expect(isOlderBinary({ kind: 'read', value: {}, missing: [] })).toBe(false)
})

test('a run that exits non-zero with no document keeps its exit status beside why', async ($, on) => {
  machine(on, FOUND, undefined, {
    script: scripted({ 'graph list --output-format json': { exitCode: 2, stderr: 'apogee graph: the store is locked\n' } }),
  })
  await $.session.start(START)

  expect((await apogee($, 'graphs')).text).toBe(`${BIN}/apogee graph list --output-format json answered no document: exited with status 2: apogee graph: the store is locked`)
})
