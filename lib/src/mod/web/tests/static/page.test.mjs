// The page's loop (web/static/page.js), over a stand-in server and clock:
// the reads on open, one at a time in the page's order; Read again; the
// training read every 15 s while the tab is visible and none while hidden;
// the last good reading kept beside a later failure.
import assert from 'node:assert/strict'
import { test } from 'node:test'

import { Page } from '../../static/page.js'
import { answered } from './support.mjs'

const FIXTURES = { version: 'version-release', roles: 'roles-structured', models: 'models-web', training: 'training-web', ledger: 'ledger-web', graphs: 'graphs-web', knowledge: 'knowledge-seven' }

/** A stand-in server: each read answers its fixture after a tick, logging when it began and ended. */
function standIn() {
  const log = []
  let open = 0
  let most = 0
  const answers = {}
  const later = () => new Promise((resolve) => setImmediate(resolve))
  return {
    log,
    answers,
    get most() {
      return most
    },
    read: async (name) => {
      open += 1
      most = Math.max(most, open)
      log.push(name)
      await later()
      open -= 1
      const override = answers[name]
      return typeof override === 'function' ? override() : (override ?? answered(FIXTURES[name]))
    },
    jobs: async () => {
      open += 1
      most = Math.max(most, open)
      log.push('jobs')
      await later()
      open -= 1
      return { status: 200, body: { jobs: [] } }
    },
  }
}

function pageOver(server, clock, visible) {
  return new Page({ read: server.read, jobs: server.jobs, now: () => clock.now, isVisible: () => visible.is })
}

test('opening reads the header and every section once, one read at a time, in the page’s order', async () => {
  const server = standIn()
  const page = pageOver(server, { now: 0 }, { is: true })
  let changes = 0
  page.onChange(() => (changes += 1))
  await page.readAll()
  assert.deepEqual(server.log, ['version', 'jobs', 'roles', 'models', 'training', 'ledger', 'graphs', 'knowledge'])
  assert.equal(server.most, 1)
  assert.ok(changes >= 8)
  assert.equal(page.face().header.version, 'Apogee 0.2.4 · release channel')
  assert.equal(page.face().header.reading, false)
})

test('Read again reads every section again; asked twice at once, the reads still go one at a time', async () => {
  const server = standIn()
  const page = pageOver(server, { now: 0 }, { is: true })
  await page.readAll()
  server.log.length = 0
  await Promise.all([page.readAll(), page.readAll()])
  assert.equal(server.most, 1)
  assert.deepEqual(server.log, [...['version', 'jobs', 'roles', 'models', 'training', 'ledger', 'graphs', 'knowledge'], ...['version', 'jobs', 'roles', 'models', 'training', 'ledger', 'graphs', 'knowledge']])
})

test('while visible, training (and the server’s jobs) are read again every 15 s, never sooner', async () => {
  const server = standIn()
  const clock = { now: 0 }
  const page = pageOver(server, clock, { is: true })
  await page.readAll()
  server.log.length = 0
  clock.now = 14_999
  await page.tick()
  assert.deepEqual(server.log, [])
  clock.now = 15_000
  await page.tick()
  assert.deepEqual(server.log, ['jobs', 'training'])
  clock.now = 20_000
  await page.tick()
  assert.deepEqual(server.log, ['jobs', 'training'])
  clock.now = 30_000
  await page.tick()
  assert.deepEqual(server.log, ['jobs', 'training', 'jobs', 'training'])
})

test('while hidden, no read is made; once visible again, the read that is due is made', async () => {
  const server = standIn()
  const clock = { now: 0 }
  const visible = { is: true }
  const page = pageOver(server, clock, visible)
  await page.readAll()
  server.log.length = 0
  visible.is = false
  for (const at of [15_000, 30_000, 60_000, 600_000]) {
    clock.now = at
    await page.tick()
  }
  assert.deepEqual(server.log, [])
  visible.is = true
  await page.tick()
  assert.deepEqual(server.log, ['jobs', 'training'])
})

test('a tick while a read is under way makes no read of its own', async () => {
  const server = standIn()
  const clock = { now: 0 }
  const page = pageOver(server, clock, { is: true })
  await page.readAll()
  server.log.length = 0
  clock.now = 60_000
  const all = page.readAll()
  await page.tick()
  await all
  assert.deepEqual(server.log, ['version', 'jobs', 'roles', 'models', 'training', 'ledger', 'graphs', 'knowledge'])
})

test('a failed training poll keeps the last good reading with its age beside the CLI’s words', async () => {
  const server = standIn()
  const clock = { now: 0 }
  const page = pageOver(server, clock, { is: true })
  await page.readAll()
  server.answers.training = answered('models-no-config')
  clock.now = 15_000
  await page.tick()
  clock.now = 45_000
  const training = page.face().sections.find((one) => one.section === 'training')
  assert.equal(training.state.case, 'shown')
  assert.match(training.state.stale, /^Shown as read 45 s ago; the latest read failed: apogee models: .*\(exited with status 1\)$/)
  assert.equal(training.body.summary, '4 runs · 1 pipeline · nothing training')
})

test('a read that throws is said as the server out of reach, and the rest of the page is read', async () => {
  const server = standIn()
  server.answers.models = () => ({ error: 'Failed to fetch' })
  const page = pageOver(server, { now: 0 }, { is: true })
  await page.readAll()
  const face = page.face()
  assert.equal(face.sections.find((one) => one.section === 'models').state.words, 'the page could not reach its server: Failed to fetch')
  assert.equal(face.sections.find((one) => one.section === 'knowledge').state.case, 'shown')
})

// --- 3c: the server's events, the 5 s poll while a pipeline runs, an action's read-back ---

test('while a pipeline is followed, training is read again every 5 s; once it ends, every 15 s', async () => {
  const server = standIn()
  const clock = { now: 0 }
  const page = pageOver(server, clock, { is: true })
  await page.readAll()
  await page.event('training', { kind: 'following', pipeline: 'pipe-1', source: 'stream' })
  server.log.length = 0
  clock.now = 4_999
  await page.tick()
  assert.deepEqual(server.log, [])
  clock.now = 5_000
  await page.tick()
  assert.deepEqual(server.log, ['jobs', 'training'])
  await page.event('training', { kind: 'ended', pipeline: 'pipe-1', status: 'complete', cancelled: false })
  server.log.length = 0
  clock.now = 10_000
  await page.tick()
  assert.deepEqual(server.log, [])
})

test('a run’s end, as the server says it, reads training and the ledger again and shows how it ended', async () => {
  const server = standIn()
  const page = pageOver(server, { now: 0 }, { is: true })
  await page.readAll()
  await page.event('training', { kind: 'following', pipeline: 'pipe-1', source: 'stream' })
  await page.event('training', { kind: 'event', pipeline: 'pipe-1', event: { type: 'stage', index: 1, count: 1, label: 'a', state: 'training' } })
  server.log.length = 0
  await page.event('training', { kind: 'ended', pipeline: 'pipe-1', status: 'aborted', cancelled: false })
  assert.deepEqual(server.log, ['training', 'ledger'])
  const live = page.face().sections.find((one) => one.section === 'training').body.live
  assert.equal(live.note, 'The pipeline aborted: training and the ledger read again.')
  server.log.length = 0
  await page.event('training', { kind: 'event', pipeline: 'other', event: { type: 'notice', text: 'x' } })
  await page.event('hello', {})
  assert.deepEqual(server.log, [])
})

test('a job’s end on the stream reads the server’s jobs; an action another tab runs makes the buttons busy', async () => {
  const server = standIn()
  const page = pageOver(server, { now: 0 }, { is: true })
  await page.readAll()
  server.log.length = 0
  server.jobs = async () => {
    server.log.push('jobs')
    return { status: 200, body: { jobs: [{ id: 'job-3', name: 'promote', command: '/x/apogee train promote r --as tuned', state: 'running' }] } }
  }
  page.server.jobs = server.jobs
  await page.event('job', { job: 'job-3', kind: 'started' })
  assert.deepEqual(server.log, [])
  await page.event('job', { job: 'job-2', kind: 'ended', exit_code: 0 })
  assert.deepEqual(server.log, ['jobs'])
  const ledger = page.face().sections.find((one) => one.section === 'ledger').body
  assert.equal(ledger.ledgers[0].rollBack.label, 'Promoting is running…')
})

test('an action’s end reads the server’s jobs, the ledger, models and training again, one at a time', async () => {
  const server = standIn()
  let plans = 0
  const page = new Page({
    read: server.read,
    jobs: server.jobs,
    plan: async () => ({ status: 200, body: { plan: `p${(plans += 1)}`, command: '/x/apogee train rollback tuned --output-format json' } }),
    run: async () => ({ status: 200, body: { job: 'job-1' } }),
    now: () => 0,
    isVisible: () => true,
    sleep: async () => undefined,
  })
  await page.readAll()
  // The stand-in's jobs list no job-1 until the action's own read of them ends it.
  page.actions.server.jobs = async () => ({ status: 200, body: { jobs: [{ id: 'job-1', name: 'rollback', command: 'x', state: 'ended', exit_code: 0, stdout: 'rolled back tuned: v2 -> v1', stderr: '' }] } })
  const ledgerRow = page.face().sections.find((one) => one.section === 'ledger').body.ledgers[0]
  await page.actions.askRollback(ledgerRow.rollBack.backend, ledgerRow.rollBack.active, ledgerRow.rollBack.below)
  assert.equal(page.face().confirm.command, '/x/apogee train rollback tuned --output-format json')
  server.log.length = 0
  await page.actions.runIt()
  assert.deepEqual(server.log, ['jobs', 'ledger', 'models', 'training'])
  assert.equal(server.most, 1)
  assert.deepEqual(page.face().outcome, { tone: 'ok', title: 'Rolled back (exit 0).', lines: ['rolled back tuned: v2 -> v1', 'The ledger now says tuned’s active version is v2.'] })
})
