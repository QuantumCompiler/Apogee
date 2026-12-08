// The live view (web/static/live.js and words/live.js, the mod's 3c): the
// server's `training` events folded into what a running pipeline shows --
// its stages and each one's state, the newest iteration's numbers -- from
// its stream or, polled, from `train pipeline status`; and its end by what
// the exit means.
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { test } from 'node:test'
import { fileURLToPath } from 'node:url'

import { nextLive } from '../../static/live.js'
import { LIVE_WORDS, liveFace } from '../../static/words/live.js'
import { fixture } from './support.mjs'

const PIPE = 'pipe-20261208-123058'

/** The recorded run's events, as the server publishes them (pipeline_attached is the watch's, never published). */
function recordedEvents() {
  const path = join(dirname(fileURLToPath(import.meta.url)), '..', 'fixtures', 'pipeline-attach.jsonl')
  return readFileSync(path, 'utf8')
    .split('\n')
    .filter((line) => line !== '')
    .map((line) => JSON.parse(line))
    .filter((event) => event.type !== 'pipeline_attached')
    .map((event) => ({ kind: 'event', pipeline: PIPE, event }))
}

const following = { kind: 'following', pipeline: PIPE, source: 'stream' }

function fold(events, live = undefined) {
  return events.reduce(nextLive, live)
}

test('mid-run from its stream: each stage and its state, the newest iteration’s numbers', () => {
  const events = recordedEvents()
  const live = fold([following, ...events.slice(0, 19)])
  const face = liveFace(live)
  assert.equal(face.pipeline, PIPE)
  assert.equal(face.source, 'from its stream')
  assert.deepEqual(face.stages, [
    { label: 'a', state: 'training' },
    { label: 'b', state: 'pending' },
  ])
  assert.equal(face.latest, 'stage 1 · iteration 12 of 20 · loss 1.22 · lr 0.0001 · 10 it/s')
  assert.equal(face.note, undefined)
})

test('before its first iteration it says it is waiting for one', () => {
  const face = liveFace(fold([following, ...recordedEvents().slice(0, 4)]))
  assert.equal(face.latest, undefined)
  assert.equal(face.note, LIVE_WORDS.waiting)
  assert.equal(LIVE_WORDS.waiting, 'Following the pipeline: no iteration yet.')
})

test('the whole recorded run: both stages passed, the last iteration, its end by what it means', () => {
  const live = fold([following, ...recordedEvents(), { kind: 'ended', pipeline: PIPE, status: 'complete', cancelled: false }])
  const face = liveFace(live)
  assert.deepEqual(face.stages, [
    { label: 'a', state: 'passed' },
    { label: 'b', state: 'passed' },
  ])
  assert.equal(face.latest, 'stage 2 · iteration 20 of 20 · loss 0.42 · lr 0.0001 · 10 it/s')
  assert.equal(face.ended, true)
  assert.equal(face.note, 'The pipeline completed: training and the ledger read again.')
})

test('an aborted or failed run and a cancelled one are said apart', () => {
  const base = fold([following, ...recordedEvents().slice(0, 10)])
  assert.equal(liveFace(nextLive(base, { kind: 'ended', pipeline: PIPE, status: 'aborted', cancelled: false })).note, 'The pipeline aborted: training and the ledger read again.')
  assert.equal(liveFace(nextLive(base, { kind: 'ended', pipeline: PIPE, status: 'failed', cancelled: false })).note, 'The pipeline failed: training and the ledger read again.')
  assert.equal(liveFace(nextLive(base, { kind: 'ended', pipeline: PIPE, status: 'aborted', cancelled: true })).note, 'The pipeline was cancelled: training and the ledger read again.')
  assert.equal(liveFace(nextLive(base, { kind: 'ended', pipeline: PIPE, status: null, cancelled: false })).note, 'The pipeline ended: training and the ledger read again.')
})

test('polled: the stages as train pipeline status says them, and why it is polled', () => {
  const document = fixture('actions-recorded').pipeline_status
  const running = JSON.parse(JSON.stringify(document))
  running.pipeline.status = 'running'
  running.pipeline.stages[1].status = 'training'
  const live = fold([
    { kind: 'following', pipeline: PIPE, source: 'poll', why: 'older' },
    { kind: 'polled', pipeline: PIPE, document: running },
  ])
  const face = liveFace(live)
  assert.equal(face.source, 'from train status, every 5 s')
  assert.deepEqual(face.stages, [
    { label: 'a', state: 'passed' },
    { label: 'b', state: 'training' },
  ])
  assert.equal(face.latest, undefined)
  assert.equal(face.note, LIVE_WORDS.older)
  const unlogged = liveFace(fold([{ kind: 'following', pipeline: PIPE, source: 'poll', why: 'unlogged' }]))
  assert.equal(unlogged.note, LIVE_WORDS.unlogged)
})

test('a new pipeline starts the view afresh; events of another pipeline, or before any, are passed over', () => {
  const live = fold([following, ...recordedEvents().slice(0, 19)])
  const next = nextLive(live, { kind: 'following', pipeline: 'pipe-2', source: 'stream' })
  assert.deepEqual(liveFace(next).stages, [])
  assert.equal(nextLive(next, { kind: 'event', pipeline: PIPE, event: { type: 'stage', index: 1, label: 'a', state: 'passed' } }), next)
  assert.equal(nextLive(undefined, { kind: 'event', pipeline: PIPE, event: { type: 'notice', text: 'x' } }), undefined)
  assert.equal(nextLive(next, { kind: 'mystery' }), next)
  assert.equal(liveFace(undefined), undefined)
})

test('an unknown stage state or a number missing is shown as far as it goes', () => {
  const live = fold([
    following,
    { kind: 'event', pipeline: PIPE, event: { type: 'stage', index: 1, count: 1, label: 'a', state: 'thinking' } },
    { kind: 'event', pipeline: PIPE, event: { type: 'iteration', iteration: 3, stage: 1 } },
  ])
  const face = liveFace(live)
  assert.deepEqual(face.stages, [{ label: 'a', state: 'thinking' }])
  assert.equal(face.latest, 'stage 1 · iteration 3')
})
