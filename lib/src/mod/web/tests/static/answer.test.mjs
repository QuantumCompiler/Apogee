// What a read's answer gives the page (web/static/documents/answer.js): a
// document read whatever the exit status, an older binary (106 or 109 with
// no document), an empty store before the CLI's 65a, or a failure in the
// CLI's words -- and the last good reading kept beside a later failure.
import assert from 'node:assert/strict'
import { test } from 'node:test'

import { nextRead, outcomeOf } from '../../static/documents/answer.js'
import { answered, fixture } from './support.mjs'

test('a document is read, with what it lacked', () => {
  const outcome = outcomeOf('models', answered('models-web'))
  assert.equal(outcome.kind, 'document')
  assert.equal(outcome.value.rows.length, 6)
  assert.deepEqual(outcome.missing, [])
})

test('a document is read whatever the exit status', () => {
  const body = { ...fixture('training-fresh'), exit_code: 1, stderr: 'apogee train: something\n' }
  assert.equal(outcomeOf('training', { status: 200, body }).kind, 'document')
})

test('the version line is read from text', () => {
  const outcome = outcomeOf('version', answered('version-dev'))
  assert.equal(outcome.kind, 'document')
  assert.equal(outcome.value.channel, 'dev')
  const odd = outcomeOf('version', { status: 200, body: { ...fixture('version-dev'), text: 'hello\n' } })
  assert.deepEqual(odd, { kind: 'failed', words: 'apogee version printed a line this page does not read' })
})

test('exit 106 or 109 with no document is an older binary', () => {
  assert.deepEqual(outcomeOf('graphs', answered('graphs-older')), { kind: 'older' })
  assert.deepEqual(outcomeOf('roles', answered('roles-refused-109')), { kind: 'older' })
})

test('exit 106 with a document is the document, not an older binary', () => {
  const body = { ...fixture('graphs-web'), exit_code: 106 }
  assert.equal(outcomeOf('graphs', { status: 200, body }).kind, 'document')
})

test('knowledge’s missing collection (before 65a) is an empty store, not a failure', () => {
  assert.deepEqual(outcomeOf('knowledge', answered('knowledge-no-collection')), { kind: 'empty' })
})

test('the same sentence from another read is a failure', () => {
  const body = { ...fixture('knowledge-no-collection'), name: 'graphs' }
  assert.equal(outcomeOf('graphs', { status: 200, body }).kind, 'failed')
})

test('a failure is said in the CLI’s words: its last stderr line and its exit', () => {
  assert.deepEqual(outcomeOf('models', answered('models-no-config')), {
    kind: 'failed',
    words: "apogee models: /Users/someone/.apogee/config/config.json: cannot open config file (run 'apogee config init' to create one) (exited with status 1)",
  })
  const silent = { ...fixture('models-no-config'), stderr: '' }
  assert.deepEqual(outcomeOf('models', { status: 200, body: silent }), { kind: 'failed', words: 'apogee said nothing (exited with status 1)' })
  const signalled = { ...fixture('models-no-config'), exit_code: -9, stderr: '' }
  assert.equal(outcomeOf('models', { status: 200, body: signalled }).words, 'apogee said nothing (ended by signal 9)')
})

test('exit 0 with no document, and a document that is no object, are said', () => {
  const none = { ...fixture('models-fresh'), document: null }
  assert.deepEqual(outcomeOf('models', { status: 200, body: none }), { kind: 'failed', words: 'apogee printed something that is not one JSON document' })
  const array = { ...fixture('models-fresh'), document: [1] }
  assert.deepEqual(outcomeOf('models', { status: 200, body: array }), { kind: 'failed', words: 'apogee printed a document this page does not read' })
})

test('the server’s own refusals: a hung read, one that could not start, a refused request, no server', () => {
  const hung = { status: 504, body: { ...fixture('models-fresh'), document: null, exit_code: null, stderr: 'loading\n', error: 'models did not answer within 30 s' } }
  assert.deepEqual(outcomeOf('models', hung), { kind: 'failed', words: 'loading -- models did not answer within 30 s' })
  const unstarted = { status: 502, body: { ...fixture('models-fresh'), document: null, exit_code: null, stderr: '', error: 'could not run models: No such file or directory' } }
  assert.deepEqual(outcomeOf('models', unstarted), { kind: 'failed', words: 'could not run models: No such file or directory' })
  const refused = { status: 403, body: { error: 'request refused: no session -- open it from Claude: /apogee web' } }
  assert.deepEqual(outcomeOf('models', refused), { kind: 'failed', words: 'request refused: no session -- open it from Claude: /apogee web' })
  assert.deepEqual(outcomeOf('models', { error: 'Failed to fetch' }), { kind: 'failed', words: 'the page could not reach its server: Failed to fetch' })
})

test('a read: its good document and when; a later failure kept beside it; a later good one replacing both', () => {
  const good = nextRead({}, outcomeOf('models', answered('models-web')), 1000)
  assert.equal(good.good.at, 1000)
  assert.equal(good.failure, undefined)
  const failed = nextRead(good, outcomeOf('models', answered('models-no-config')), 5000)
  assert.equal(failed.good.at, 1000)
  assert.equal(failed.good.value.rows.length, 6)
  assert.match(failed.failure, /cannot open config file/)
  const again = nextRead(failed, outcomeOf('models', answered('models-fresh')), 9000)
  assert.deepEqual(again.good.value.rows, [])
  assert.equal(again.failure, undefined)
})

test('a read: older and empty replace what was kept; a failure with nothing kept is a failure alone', () => {
  const good = nextRead({}, outcomeOf('graphs', answered('graphs-web')), 1000)
  assert.deepEqual(nextRead(good, { kind: 'older' }, 2000), { older: true })
  assert.deepEqual(nextRead(good, { kind: 'empty' }, 2000), { empty: true, at: 2000 })
  assert.deepEqual(nextRead({}, { kind: 'failed', words: 'x' }, 2000), { failure: 'x' })
})
