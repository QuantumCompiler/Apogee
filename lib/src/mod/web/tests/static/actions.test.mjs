// Promote and Roll back on the page (web/static/actions.js, the mod's 3c):
// who is offered what, the dialog's command as the server planned it, Run it
// running that plan once, the outcome as the CLI wrote it with the ledger
// read again, and one action at a time.
import assert from 'node:assert/strict'
import { test } from 'node:test'

import { Actions, isPromotable, outcomeWords, promoteTargets, rollbackTarget } from '../../static/actions.js'
import { decodeLedger } from '../../static/documents/ledger.js'
import { decodeModels } from '../../static/documents/models.js'
import { fixture } from './support.mjs'

const RECORDED = fixture('actions-recorded')
const BINARY = '/Users/you/.local/bin/apogee'

const models = (name) => decodeModels(fixture(name).document).value
const ledgers = (document) => decodeLedger(document).value.ledgers

test('Promote targets the configured llamacpp and mlx backends, each once', () => {
  assert.deepEqual(promoteTargets(models('models-web')), ['tuned'])
  assert.deepEqual(promoteTargets(decodeModels(RECORDED.models).value), ['spikemodel'])
  const rows = [
    { backend: 'a', backendType: 'mlx' },
    { backend: 'b', backendType: 'llamacpp' },
    { backend: 'a', backendType: 'mlx' },
    { backend: '(not configured)', backendType: 'llamacpp' },
    { backend: 'c', backendType: 'mock' },
    { backend: 'd', backendType: 'anthropic' },
  ]
  assert.deepEqual(promoteTargets({ rows }), ['a', 'b'])
  assert.deepEqual(promoteTargets(undefined), [])
})

test('Promote is offered on a complete run whose gate did not fail', () => {
  assert.equal(isPromotable({ status: 'complete', evalPassed: true }), true)
  assert.equal(isPromotable({ status: 'complete' }), true)
  assert.equal(isPromotable({ status: 'complete', evalPassed: false }), false)
  assert.equal(isPromotable({ status: 'running' }), false)
  assert.equal(isPromotable({ status: 'failed' }), false)
})

test('Roll back is offered only where a kept version sits below the active one', () => {
  assert.equal(rollbackTarget(ledgers(fixture('ledger-web').document)[0]), 1)
  assert.equal(rollbackTarget(ledgers(RECORDED.versions)[0]), 1)
  assert.equal(rollbackTarget({ active: 1, versions: [{ version: 1, pruned: false }] }), undefined)
  assert.equal(rollbackTarget({ active: 3, versions: [{ version: 1, pruned: false }, { version: 2, pruned: true }, { version: 3, pruned: false }] }), 1)
  assert.equal(rollbackTarget({ active: 3, versions: [{ version: 2, pruned: true }, { version: 3, pruned: false }] }), undefined)
  assert.equal(rollbackTarget({ active: undefined, versions: [{ version: 1, pruned: false }] }), undefined)
})

/** A stand-in server: plans answer the command the real server would, runs start jobs that end as `ending` says. */
function standIn({ ending = RECORDED.promote_json, runAnswer } = {}) {
  const calls = []
  let jobState = 'running'
  let plans = 0
  const server = {
    calls,
    finish() {
      jobState = 'ended'
    },
    plan: async (action, params) => {
      calls.push(['plan', action, params])
      plans += 1
      const words = action === 'promote' ? ['train', 'promote', params.run, '--as', params.backend] : ['train', 'rollback', params.backend]
      return { status: 200, body: { plan: `plan-${plans}`, command: [BINARY, ...words, '--output-format', 'json'].join(' ') } }
    },
    run: async (id) => {
      calls.push(['run', id])
      return runAnswer ?? { status: 200, body: { job: 'job-1' } }
    },
    jobs: async () => {
      calls.push(['jobs'])
      const job = { id: 'job-1', name: 'promote', command: 'x', state: jobState, exit_code: jobState === 'ended' ? ending.exit_code : null, stdout: ending.stdout.replace(/\n$/, ''), stderr: ending.stderr.replace(/\n$/, '') }
      return { status: 200, body: { jobs: [job] } }
    },
  }
  return server
}

function actionsOver(server, { reRead } = {}) {
  let ticks = 0
  const actions = new Actions({
    plan: server.plan,
    run: server.run,
    jobs: server.jobs,
    // The poll's wait: the job ends on the second look.
    sleep: async () => {
      ticks += 1
      if (ticks === 2) server.finish()
    },
    onEnded: reRead ?? (async () => ledgers(RECORDED.versions)),
    changed: () => undefined,
  })
  return actions
}

test('the dialog shows the server’s command verbatim; a new pick asks for a new plan; Cancel runs nothing', async () => {
  const server = standIn()
  const actions = actionsOver(server)
  await actions.askPromote('pipe-20261208-123058-s1', ['spikemodel', 'other'])
  let confirm = actions.state.confirm
  assert.equal(confirm.kind, 'promote')
  assert.equal(confirm.command, `${BINARY} train promote pipe-20261208-123058-s1 --as spikemodel --output-format json`)
  assert.deepEqual(confirm.options, ['spikemodel', 'other'])
  assert.equal(confirm.title, 'Promote pipe-20261208-123058-s1 to spikemodel?')
  await actions.choose('other')
  confirm = actions.state.confirm
  assert.equal(confirm.backend, 'other')
  assert.equal(confirm.command, `${BINARY} train promote pipe-20261208-123058-s1 --as other --output-format json`)
  assert.equal(confirm.plan, 'plan-2')
  actions.cancel()
  assert.equal(actions.state.confirm, undefined)
  assert.deepEqual(
    server.calls.map((call) => call[0]),
    ['plan', 'plan'],
  )
})

test('Run it runs the plan once, says the outcome as the CLI wrote it, and reads the ledger again for the active version', async () => {
  const server = standIn()
  let reReads = 0
  const actions = actionsOver(server, {
    reRead: async () => {
      reReads += 1
      return ledgers(RECORDED.versions)
    },
  })
  await actions.askPromote('pipe-20261208-123058-s1', ['spikemodel'])
  const running = actions.runIt()
  assert.equal(actions.state.confirm, undefined)
  await running
  assert.deepEqual(
    server.calls.filter((call) => call[0] === 'run'),
    [['run', 'plan-1']],
  )
  assert.equal(reReads, 1)
  assert.equal(actions.state.running, undefined)
  assert.deepEqual(actions.state.outcome, {
    tone: 'ok',
    title: 'Promoted (exit 0).',
    lines: ['spikemodel: v2, was v1', 'The ledger now says spikemodel’s active version is v2.'],
  })
})

test('a refusal is said in the CLI’s words with its exit, and the ledger is read again all the same', async () => {
  const server = standIn({ ending: RECORDED.rollback_oldest })
  let reReads = 0
  const actions = actionsOver(server, {
    reRead: async () => {
      reReads += 1
      return [{ backend: 'spikemodel', active: 1, versions: [] }]
    },
  })
  await actions.askRollback('spikemodel', 2, 1)
  assert.equal(actions.state.confirm.title, 'Roll back spikemodel to v1?')
  await actions.runIt()
  assert.equal(reReads, 1)
  assert.deepEqual(actions.state.outcome, {
    tone: 'failed',
    title: 'Roll back failed (exited with status 1).',
    lines: ["apogee train: v1 is the oldest version of 'spikemodel' -- nothing below it to roll back to", 'The ledger now says spikemodel’s active version is v1.'],
  })
})

test('the outcome words: the text form as written, JSON summed up, a child that could not start, a signal', () => {
  assert.deepEqual(outcomeWords('promote', { exit_code: 0, stdout: RECORDED.promote_text.stdout, stderr: '' }), {
    tone: 'ok',
    title: 'Promoted (exit 0).',
    lines: RECORDED.promote_text.stdout.replace(/\n+$/, '').split('\n'),
  })
  assert.deepEqual(outcomeWords('rollback', { exit_code: 0, stdout: RECORDED.rollback_json.stdout, stderr: '' }).lines, ['spikemodel: v1, was v2; nothing was deleted'])
  const created = { ...JSON.parse(RECORDED.promote_json.stdout), previous: null }
  assert.deepEqual(outcomeWords('promote', { exit_code: 0, stdout: JSON.stringify(created), stderr: '' }).lines, ['spikemodel: v2, a new backend'])
  assert.deepEqual(outcomeWords('rollback', { exit_code: null, stdout: '', stderr: 'could not run rollback: No such file or directory' }), {
    tone: 'failed',
    title: 'Roll back could not start.',
    lines: ['could not run rollback: No such file or directory'],
  })
  assert.equal(outcomeWords('promote', { exit_code: -15, stdout: '', stderr: '' }).title, 'Promote failed (ended by signal 15).')
  assert.deepEqual(outcomeWords('promote', { exit_code: 2, stdout: 'only stdout\n', stderr: '' }).lines, ['only stdout'])
})

test('while one runs, a second press is refused naming it, and nothing is planned', async () => {
  const server = standIn()
  let release
  const actions = new Actions({
    plan: server.plan,
    run: server.run,
    jobs: server.jobs,
    sleep: () => new Promise((resolve) => (release = resolve)),
    onEnded: async () => [],
    changed: () => undefined,
  })
  await actions.askPromote('r1', ['spikemodel'])
  const running = actions.runIt()
  await new Promise((resolve) => setImmediate(resolve))
  assert.deepEqual(actions.busy(), { kind: 'promote', what: 'Promoting', command: `${BINARY} train promote r1 --as spikemodel --output-format json` })
  const planned = server.calls.filter((call) => call[0] === 'plan').length
  await actions.askRollback('spikemodel', 2, 1)
  assert.equal(actions.state.confirm, undefined)
  assert.equal(server.calls.filter((call) => call[0] === 'plan').length, planned)
  assert.deepEqual(actions.state.outcome, {
    tone: 'refused',
    title: 'One action at a time: Promoting is running.',
    lines: [`${BINARY} train promote r1 --as spikemodel --output-format json`],
  })
  server.finish()
  release()
  await running
})

test('an action another tab runs, seen in the server’s jobs, makes this page busy too', async () => {
  const server = standIn()
  const actions = actionsOver(server)
  actions.seeJobs({ jobs: [{ id: 'job-9', name: 'rollback', command: `${BINARY} train rollback tuned`, state: 'running' }] })
  assert.deepEqual(actions.busy(), { kind: 'rollback', what: 'Rolling back', command: `${BINARY} train rollback tuned` })
  await actions.askPromote('r1', ['tuned'])
  assert.equal(actions.state.confirm, undefined)
  assert.equal(actions.state.outcome.title, 'One action at a time: Rolling back is running.')
  actions.seeJobs({ jobs: [{ id: 'job-9', name: 'rollback', command: 'x', state: 'ended' }] })
  assert.equal(actions.busy(), undefined)
})

test('a run the server refuses (409) is said in its words and runs nothing', async () => {
  const server = standIn({ runAnswer: { status: 409, body: { error: 'the plan is older than 120 s: plan the action again' } } })
  const actions = actionsOver(server)
  await actions.askRollback('tuned', 2, 1)
  await actions.runIt()
  assert.deepEqual(actions.state.outcome, { tone: 'failed', title: 'Roll back was not run.', lines: ['the plan is older than 120 s: plan the action again'] })
  assert.equal(server.calls.filter((call) => call[0] === 'jobs').length, 0)
  assert.equal(actions.state.running, undefined)
})

test('a plan the server refuses leaves the dialog without a command to run', async () => {
  const server = standIn()
  server.plan = async () => ({ status: 400, body: { error: 'promote: run is not one name takes' } })
  const actions = actionsOver(server)
  await actions.askPromote('r1', ['tuned'])
  assert.equal(actions.state.confirm.plan, undefined)
  assert.equal(actions.state.confirm.failure, 'promote: run is not one name takes')
  await actions.runIt()
  assert.equal(server.calls.filter((call) => call[0] === 'run').length, 0)
})
