// The page's words (web/static/words/): pure, the reads' state in, the
// header and each section's view out, in the order and words design 2a draws
// (lib/design/prototype/source/presentation/mod/, WebWords.ts and
// WebPageViewModel.ts): 3b's sections, and since 3c Promote, Roll back, the
// dialog, the outcome and the live view; since 3e the timeline's order, the
// graph view and search (richer.test.mjs holds those).
import assert from 'node:assert/strict'
import { test } from 'node:test'

import { nextRead, outcomeOf } from '../../static/documents/answer.js'
import { pageFace } from '../../static/words/sections.js'
import { NEWEST_RECORDS, POLL_MS, READS, SECTIONS, ageText, stamp } from '../../static/words/words.js'
import { answered, fixture, withDocument } from './support.mjs'

const AT = 1_000_000

/** The reads' state after each named fixture answered at AT. */
function stateOf(fixtures, jobs = { jobs: [] }) {
  const reads = {}
  for (const [name, file] of Object.entries(fixtures)) {
    const answer = typeof file === 'string' ? answered(file) : file
    reads[name] = nextRead({}, outcomeOf(name, answer), AT)
  }
  return { reads, jobs: nextRead({}, outcomeOf('jobs', { status: 200, body: jobs }), AT), reading: false }
}

const WEB = { version: 'version-release', roles: 'roles-structured', models: 'models-web', training: 'training-web', ledger: 'ledger-web', graphs: 'graphs-web', knowledge: 'knowledge-seven' }

function section(face, name) {
  return face.sections.find((one) => one.section === name)
}

test('the reads and sections, in the design’s order, keys and read words', () => {
  assert.deepEqual(READS, ['version', 'roles', 'models', 'training', 'ledger', 'graphs', 'knowledge'])
  assert.equal(NEWEST_RECORDS, 5)
  assert.equal(POLL_MS, 15_000)
  const face = pageFace(stateOf(WEB), AT)
  assert.deepEqual(
    face.sections.map((one) => [one.section, one.title, one.key, one.read]),
    [
      ['jobs', 'Running now', '1', undefined],
      ['roles', 'Roles', '2', 'apogee models status'],
      ['models', 'Backends and models', '3', 'apogee models list'],
      ['training', 'Training', '4', 'apogee train status'],
      ['ledger', 'Version ledger', '5', 'apogee train versions'],
      ['graphs', 'Graphs', '6', 'apogee graph list'],
      ['knowledge', 'Knowledge', '7', 'apogee knowledge list'],
    ],
  )
  assert.deepEqual(SECTIONS.map((one) => one.section), face.sections.map((one) => one.section))
})

test('the header: the binary’s version and channel, its build, Read again on r', () => {
  const face = pageFace(stateOf(WEB), AT)
  assert.deepEqual(face.header, { title: 'Apogee', version: 'Apogee 0.2.4 · release channel', build: '1ddeb899, 2026-12-08, macos-arm64', readAgain: 'Read again', reading: false, keys: 'r' })
  const unread = pageFace({ reads: {}, jobs: {}, reading: true }, AT)
  assert.equal(unread.header.version, 'Reading apogee version…')
  assert.equal(unread.header.readAgain, 'Reading…')
  assert.equal(section(unread, 'roles').state.case, 'reading')
  assert.equal(section(unread, 'roles').state.words, 'Reading apogee models status…')
  const noChannel = pageFace(stateOf({ version: { status: 200, body: { ...fixture('version-release'), text: 'apogee 0.2.1\n' } } }), AT)
  assert.equal(noChannel.header.version, 'Apogee 0.2.1 · its channel not said')
})

test('jobs: nothing running, or the server’s jobs and train status’s running runs', () => {
  assert.deepEqual(section(pageFace(stateOf(WEB), AT), 'jobs').body, { rows: [], empty: 'Nothing running: Promote and Roll back run here once you confirm them.' })
  const training = withDocument('training-web', { ...fixture('training-web').document, running: ['20261208-1'] })
  const jobs = { jobs: [{ id: 'job-1', name: 'rollback', command: '/x/apogee train rollback tuned', state: 'running' }, { id: 'job-0', name: 'promote', command: '/x/apogee train promote r --as tuned', state: 'ended' }] }
  const face = pageFace(stateOf({ ...WEB, training }, jobs), AT)
  assert.deepEqual(section(face, 'jobs').body.rows, [
    { what: 'Rolling back', command: '/x/apogee train rollback tuned' },
    { what: 'Training', command: '20261208-1' },
  ])
})

test('roles: 65b’s roles as data, each with where it came from', () => {
  const body = section(pageFace(stateOf(WEB), AT), 'roles').body
  assert.equal(body.lead, undefined)
  assert.equal(body.textual, false)
  assert.deepEqual(body.rows[0], { role: 'chat', backend: 'clerk', from: 'via models.default' })
  const fresh = section(pageFace(stateOf({ roles: 'roles-fresh' }), AT), 'roles').body
  assert.deepEqual(fresh.rows[0], { role: 'chat', backend: 'not set', from: '' })
  assert.deepEqual(fresh.rows[3], { role: 'vision', backend: 'not set', from: 'runs on the chat’s backend once one is set' })
})

test('roles: before 65b, the display text as the binary says it, under the design’s lead', () => {
  const body = section(pageFace(stateOf({ roles: 'roles-textual' }), AT), 'roles').body
  assert.equal(body.lead, 'As this apogee says them (each role’s backend arrives as data with apogee 0.2.4):')
  assert.equal(body.textual, true)
  assert.deepEqual(body.rows[1], { role: 'embedding', backend: 'clerk   (via models.default)', from: '' })
})

test('models: local, cloud and other, as the design groups them; none is said', () => {
  const body = section(pageFace(stateOf(WEB), AT), 'models').body
  assert.deepEqual(body.groups.map((group) => [group.title, group.rows.map((row) => row.name)]), [
    ['Local', ['tiny/gguf/ee07d8c41e2a', 'tiny/safetensors/aaaaaaaaaaaa', 'tuned']],
    ['Cloud', ['claude']],
    ['Other', ['clerk', 'scribe']],
  ])
  assert.deepEqual(body.groups[0].rows[0], { name: 'tiny/gguf/ee07d8c41e2a', type: 'stored gguf', model: 'tuned-v1.gguf', state: 'ok', note: undefined })
  assert.deepEqual(body.groups[1].rows[0], { name: 'claude', type: 'anthropic', model: 'claude-sonnet-4-5', state: 'no key', note: "no API key found; run 'apogee auth add anthropic'" })
  assert.equal(body.empty, undefined)
  assert.deepEqual(section(pageFace(stateOf({ models: 'models-fresh' }), AT), 'models').body, { groups: [], empty: 'No backends configured and no models stored.' })
})

test('training: the counts, the latest pipeline, the cycle, the recent runs', () => {
  const body = section(pageFace(stateOf(WEB), AT), 'training').body
  assert.equal(body.summary, '4 runs · 1 pipeline · nothing training')
  assert.equal(body.pipeline, 'Latest pipeline pipe-20261208-055936 (skills): complete, 2 of 2 stages passed, finished 2026-12-08 05:59')
  assert.equal(body.cycle, 'The cycle hasn’t run.')
  assert.equal(body.empty, undefined)
  assert.deepEqual(body.recent[0], {
    id: 'pipe-20261208-055936-s1',
    words: 'complete · lora · 20 iterations · loss 0.42 · gate passed · 2026-12-08 05:59',
    promote: { kind: 'promote', label: 'Promote…', busy: false, run: 'pipe-20261208-055936-s1', targets: ['tuned'] },
  })
  assert.equal(body.live, undefined)
  const cycled = withDocument('training-web', { ...fixture('training-web').document, cycle: { backend: 'tuned', anchor_version: 2, total_runs: 1, halted: true, halt_reason: 'two fails' } })
  assert.equal(section(pageFace(stateOf({ training: cycled }), AT), 'training').body.cycle, 'The cycle on tuned: anchor v2, 1 pass, halted: two fails')
  const fresh = section(pageFace(stateOf({ training: 'training-fresh' }), AT), 'training').body
  assert.equal(fresh.empty, 'Nothing trained yet: no runs, no pipeline, no cycle.')
})

test('ledger: each backend’s versions, the active one marked, the gate as a percentage', () => {
  const body = section(pageFace(stateOf(WEB), AT), 'ledger').body
  assert.equal(body.empty, undefined)
  assert.equal(body.ledgers[0].backend, 'tuned')
  assert.deepEqual(body.ledgers[0].versions, [
    { version: 'v1', number: 1, run: '20261208-055935', promotedAt: '2026-12-08T05:59:35Z', promoted: '2026-12-08 05:59', eval: '100%', active: false, pruned: false },
    { version: 'v2', number: 2, run: '20261208-055936', promotedAt: '2026-12-08T05:59:36Z', promoted: '2026-12-08 05:59', eval: '100%', active: true, pruned: false },
  ])
  assert.deepEqual(body.ledgers[0].undated, [])
  assert.deepEqual(section(pageFace(stateOf({ ledger: 'ledger-fresh' }), AT), 'ledger').body, { ledgers: [], empty: 'No version promoted yet.' })
})

test('graphs: each graph’s kind, size, last build and sources; none is said', () => {
  const body = section(pageFace(stateOf(WEB), AT), 'graphs').body
  assert.deepEqual(body.rows, [{ name: 'ingest', words: 'named · 60 entities · 82 relations · built 2026-12-08 05:59 · /Users/someone/code/ingest', open: { label: 'Open', name: 'ingest', opened: false } }])
  const unbuilt = withDocument('graphs-web', { object: 'list', data: [{ name: 'g', kind: 'collection', built: false, nodes: 1, edges: 0, last_build: null, sources: [] }] })
  assert.equal(section(pageFace(stateOf({ graphs: unbuilt }), AT), 'graphs').body.rows[0].words, 'a collection’s graph · 1 entity · 0 relations · never built')
  const broken = withDocument('graphs-web', { object: 'list', data: [{ name: 'g', kind: 'named', built: false, nodes: 0, edges: 0, last_build: null, error: 'store locked' }] })
  assert.equal(section(pageFace(stateOf({ graphs: broken }), AT), 'graphs').body.rows[0].words, 'named · unreadable: store locked')
  assert.deepEqual(section(pageFace(stateOf({ graphs: 'graphs-fresh' }), AT), 'graphs').body, { rows: [], empty: 'No graph yet: none is configured, and no collection holds one.', opened: undefined })
})

test('knowledge: the 5 newest records and how many more', () => {
  const body = section(pageFace(stateOf(WEB), AT), 'knowledge').body
  assert.equal(body.rows.length, 5)
  assert.deepEqual(body.rows[0], {
    id: 'kr-20261208T055943Z-a04361',
    decision: 'Embed the CLI\'s own exported graph page in a sandboxed frame.',
    intent: 'People asked for the graph in a browser rather than a file.',
    status: 'shipped',
    when: '2026-12-08 05:59',
  })
  assert.equal(body.more, '2 more records in knowledge: search below finds the ones that answer a question.')
  assert.equal(body.empty, undefined)
  const six = withDocument('knowledge-seven', { ...fixture('knowledge-seven').document, data: fixture('knowledge-seven').document.data.slice(0, 6) })
  assert.equal(section(pageFace(stateOf({ knowledge: six }), AT), 'knowledge').body.more, '1 more record in knowledge: search below finds the ones that answer a question.')
})

test('knowledge: a fresh store (before 65a) and 65a’s empty list say the same words, not a failure', () => {
  const before = section(pageFace(stateOf({ knowledge: 'knowledge-no-collection' }), AT), 'knowledge')
  const after = section(pageFace(stateOf({ knowledge: 'knowledge-fresh' }), AT), 'knowledge')
  assert.deepEqual(before.state, { case: 'shown' })
  assert.deepEqual(after.state, { case: 'shown' })
  assert.deepEqual(before.body, { rows: [], more: undefined, empty: 'No knowledge records yet.' })
  assert.deepEqual(after.body, before.body)
})

test('a failure with nothing kept is said in the CLI’s words, with no body', () => {
  const models = section(pageFace(stateOf({ models: 'models-no-config' }), AT), 'models')
  assert.equal(models.state.case, 'failed')
  assert.match(models.state.words, /^apogee models: .*cannot open config file.* \(exited with status 1\)$/)
  assert.equal(models.body, undefined)
})

test('a failure after a good read keeps it, with its age and the CLI’s words', () => {
  const state = stateOf(WEB)
  state.reads.models = nextRead(state.reads.models, outcomeOf('models', answered('models-no-config')), AT + 90_000)
  const models = section(pageFace(state, AT + 120_000), 'models')
  assert.equal(models.state.case, 'shown')
  assert.match(models.state.stale, /^Shown as read 2 min ago; the latest read failed: apogee models: .*\(exited with status 1\)$/)
  assert.equal(models.body.groups.length, 3)
})

test('an older binary: the section says so, its release where known, and its channel’s install', () => {
  const state = stateOf({ ...WEB, version: 'version-older', graphs: 'graphs-older', roles: 'roles-refused-109' })
  const face = pageFace(state, AT)
  assert.deepEqual(section(face, 'graphs').state, {
    case: 'older',
    words: 'This apogee (0.2.1) is too old to list graphs: graph list came with apogee 0.2.2.',
    update: 'Update it with: curl -fsSL https://raw.githubusercontent.com/QuantumCompiler/Apogee/stable/lib/scripts/install.sh | bash',
  })
  assert.equal(section(face, 'roles').state.words, 'This apogee (0.2.1) is too old to read roles: it refused models status.')
  assert.equal(section(face, 'models').state.case, 'shown')
  const dev = pageFace(stateOf({ version: 'version-dev', graphs: 'graphs-older' }), AT)
  assert.equal(section(dev, 'graphs').state.update, 'Update it with: make -C lib/src/cli install MODE=dev')
  for (const each of [face, dev]) assert.doesNotMatch(JSON.stringify(each), /apogee update/)
})

test('a field the document lacked is said under its section, never guessed', () => {
  const document = fixture('models-web').document
  const rows = document.data.map((row, index) => (index === 2 ? Object.fromEntries(Object.entries(row).filter(([key]) => key !== 'state')) : row))
  const models = section(pageFace(stateOf({ models: withDocument('models-web', { ...document, data: rows }) }), AT), 'models')
  assert.equal(models.missing, 'apogee models list lacked: data[2].state')
  assert.equal(section(pageFace(stateOf(WEB), AT), 'models').missing, undefined)
})

test('ages and stamps as the design says them', () => {
  assert.equal(ageText(40_000), '40 s')
  assert.equal(ageText(60_000), '1 min')
  assert.equal(ageText(2 * 3_600_000), '2 h')
  assert.equal(stamp('2026-12-08T05:59:36Z'), '2026-12-08 05:59')
  assert.equal(stamp('yesterday'), 'yesterday')
})

// --- 3c: the actions and the live view --------------------------------------

test('Promote is offered on complete runs only when a llamacpp or mlx backend is configured', () => {
  const none = section(pageFace(stateOf({ ...WEB, models: 'models-fresh' }), AT), 'training').body
  assert.ok(none.recent.every((run) => run.promote === undefined))
  const failedGate = withDocument('training-web', { ...fixture('training-web').document, recent_runs: [{ ...fixture('training-web').document.recent_runs[0], eval_passed: false }] })
  assert.equal(section(pageFace(stateOf({ ...WEB, training: failedGate }), AT), 'training').body.recent[0].promote, undefined)
})

test('Roll back is offered on a ledger with a version below its active one, and not otherwise', () => {
  const body = section(pageFace(stateOf(WEB), AT), 'ledger').body
  assert.deepEqual(body.ledgers[0].rollBack, { kind: 'rollback', label: 'Roll back…', busy: false, backend: 'tuned', active: 2, below: 1 })
  const document = fixture('ledger-web').document
  const oldest = withDocument('ledger-web', { ...document, data: [{ ...document.data[0], active_version: 1 }] })
  assert.equal(section(pageFace(stateOf({ ...WEB, ledger: oldest }), AT), 'ledger').body.ledgers[0].rollBack, undefined)
})

test('while an action runs, both buttons say which one, the Jobs section lists it, and the outcome and dialog are drawn from the state', () => {
  const running = { kind: 'rollback', what: 'Rolling back', command: '/x/apogee train rollback tuned' }
  const state = { ...stateOf(WEB), actions: { busy: running, running: { job: 'job-1', kind: 'rollback', command: running.command }, outcome: { tone: 'refused', title: 'One action at a time: Rolling back is running.', lines: [running.command] } } }
  const face = pageFace(state, AT)
  assert.equal(section(face, 'training').body.recent[0].promote.label, 'Rolling back is running…')
  assert.equal(section(face, 'training').body.recent[0].promote.busy, true)
  assert.equal(section(face, 'ledger').body.ledgers[0].rollBack.label, 'Rolling back is running…')
  assert.deepEqual(section(face, 'jobs').body.rows, [{ what: 'Rolling back', command: '/x/apogee train rollback tuned' }])
  assert.equal(face.outcome.title, 'One action at a time: Rolling back is running.')
  const confirm = { kind: 'promote', title: 'Promote r to tuned?', does: 'Makes …', options: ['tuned'], backend: 'tuned', command: '/x/apogee train promote r --as tuned --output-format json', plan: 'p1' }
  assert.deepEqual(pageFace({ ...stateOf(WEB), actions: { confirm } }, AT).confirm, {
    kind: 'promote',
    title: 'Promote r to tuned?',
    does: 'Makes …',
    pick: { label: 'Promote to', options: ['tuned'], chosen: 'tuned' },
    runsExactly: 'Runs exactly',
    command: '/x/apogee train promote r --as tuned --output-format json',
    planned: true,
    failed: false,
    runLabel: 'Run it',
    cancelLabel: 'Cancel',
  })
  const planning = pageFace({ ...stateOf(WEB), actions: { confirm: { ...confirm, command: undefined, plan: undefined } } }, AT).confirm
  assert.equal(planning.command, 'Asking the server for the command…')
  assert.equal(planning.planned, false)
})

test('a followed pipeline: the live view in Training and its follow in Jobs', () => {
  const live = { pipeline: 'pipe-1', source: 'stream', stages: { 1: { label: 'a', state: 'training' } }, iteration: { iteration: 2, iterations: 20, loss: 2.22, stage: 1 }, ended: undefined }
  const face = pageFace({ ...stateOf({ ...WEB, training: 'training-fresh' }), live }, AT)
  const training = section(face, 'training').body
  assert.equal(training.empty, undefined)
  assert.deepEqual(training.live, { pipeline: 'pipe-1', source: 'from its stream', stages: [{ label: 'a', state: 'training' }], latest: 'stage 1 · iteration 2 of 20 · loss 2.22', chart: { points: [], iterations: 20, stages: 1 }, note: undefined, ended: false })
  assert.deepEqual(section(face, 'jobs').body.rows, [{ what: 'Following pipe-1', command: 'apogee train pipeline attach pipe-1 --output-format stream-json' }])
})
