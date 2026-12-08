// The page's tolerant decoders (web/static/documents/), ported from the
// mod's src/data/documents/: each over its recorded document, an unknown
// field ignored, a missing one said under its path and never guessed.
import assert from 'node:assert/strict'
import { test } from 'node:test'

import { decodeGraphs } from '../../static/documents/graphs.js'
import { decodeJobs } from '../../static/documents/jobs.js'
import { decodeKnowledge } from '../../static/documents/knowledge.js'
import { decodeLedger } from '../../static/documents/ledger.js'
import { decodeModels } from '../../static/documents/models.js'
import { decodeRoles } from '../../static/documents/roles.js'
import { decodeTraining } from '../../static/documents/training.js'
import { decodeVersion } from '../../static/documents/version.js'
import { fixture } from './support.mjs'

test('the version line: the release, the build and the channel; a line not apogee’s is none', () => {
  assert.deepEqual(decodeVersion(fixture('version-release').text), { version: '0.2.4', build: '1ddeb899, 2026-12-08, macos-arm64', channel: 'release' })
  assert.deepEqual(decodeVersion(fixture('version-dev').text)?.channel, 'dev')
  assert.equal(decodeVersion('apogee 0.2.1\n')?.channel, undefined)
  assert.equal(decodeVersion('Usage: something else\n'), undefined)
  assert.equal(decodeVersion(''), undefined)
})

test('roles: 65b’s structured roles taken when present, the fields beside them', () => {
  const read = decodeRoles(fixture('roles-structured').document)
  assert.equal(read.kind, 'read')
  assert.deepEqual(read.missing, [])
  assert.equal(read.value.roles.length, 6)
  assert.deepEqual(read.value.roles[0], { role: 'chat', backend: 'clerk', from: 'default', helper: false })
  assert.deepEqual(read.value.roles[3], { role: 'vision', backend: 'clerk', from: 'default', helper: true })
})

test('roles: a fresh home’s null backends are none, never a word', () => {
  const read = decodeRoles(fixture('roles-fresh').document)
  assert.equal(read.value.roles[0].backend, undefined)
  assert.equal(read.value.roles[0].from, 'nothing')
})

test('roles: before 65b, the fields as display text and no roles', () => {
  const read = decodeRoles(fixture('roles-textual').document)
  assert.equal(read.value.roles, undefined)
  assert.deepEqual(read.value.fields[1], { field: 'embedding', value: 'clerk   (via models.default)' })
  assert.deepEqual(read.missing, [])
})

test('roles: neither roles nor fields is said as fields lacking', () => {
  const read = decodeRoles({ object: 'models.status' })
  assert.deepEqual(read.missing, ['fields'])
  assert.deepEqual(read.value.fields, [])
})

test('models: every row, the stored weights among them; an unknown field ignored', () => {
  const document = fixture('models-web').document
  const read = decodeModels({ ...document, brand_new: { x: 1 }, data: document.data.map((row) => ({ ...row, also_new: true })) })
  assert.deepEqual(read.missing, [])
  assert.equal(read.value.rows.length, 6)
  assert.deepEqual(read.value.rows[0], { backend: '(not configured)', backendType: '-', model: 'tiny/gguf/ee07d8c41e2a', section: 'local', group: 'gguf', state: 'ok', note: 'tuned-v1.gguf', format: 'gguf' })
  assert.deepEqual(read.value.rows[3], { backend: 'clerk', backendType: 'mock', model: '', section: 'local', group: 'other', state: '-' })
})

test('models: a row lacking its state is said at its path, never guessed', () => {
  const document = fixture('models-web').document
  const rows = document.data.map((row, index) => (index === 2 ? Object.fromEntries(Object.entries(row).filter(([key]) => key !== 'state')) : row))
  const read = decodeModels({ ...document, data: rows })
  assert.deepEqual(read.missing, ['data[2].state'])
  assert.equal(read.value.rows[2].state, '')
})

test('models: no data is said; text that is no object is unreadable', () => {
  assert.deepEqual(decodeModels({ object: 'list' }).missing, ['data'])
  assert.equal(decodeModels([1, 2]).kind, 'unreadable')
  assert.equal(decodeModels(null).kind, 'unreadable')
})

test('training: the runs, the pipeline and the counts, as train status lists them', () => {
  const read = decodeTraining(fixture('training-web').document)
  assert.deepEqual(read.missing, [])
  const value = read.value
  assert.equal(value.runs, 4)
  assert.equal(value.pipelines, 1)
  assert.deepEqual(value.running, [])
  assert.equal(value.activePipeline, undefined)
  assert.deepEqual(value.latestPipeline, { id: 'pipe-20261208-055936', specName: 'skills', status: 'complete', stages: 2, passed: 2, completedAt: '2026-12-08T05:59:36Z' })
  assert.equal(value.cycle, undefined)
  assert.deepEqual(value.recent[0], { id: 'pipe-20261208-055936-s1', status: 'complete', method: 'lora', iterations: 20, finalLoss: 0.42, finishedAt: '2026-12-08T05:59:36Z', evalPassed: true })
})

test('training: a fresh store; running ids as strings or objects; a cycle headline', () => {
  const fresh = decodeTraining(fixture('training-fresh').document)
  assert.deepEqual(fresh.missing, [])
  assert.equal(fresh.value.runs, 0)
  const live = decodeTraining({
    ...fixture('training-fresh').document,
    running: ['r1', { id: 'r2' }],
    active_pipeline: 'pipe-1',
    cycle: { backend: 'tuned', anchor_version: 2, total_runs: 3, halted: true, halt_reason: 'two fails' },
  })
  assert.deepEqual(live.value.running, ['r1', 'r2'])
  assert.equal(live.value.activePipeline, 'pipe-1')
  assert.deepEqual(live.value.cycle, { backend: 'tuned', anchorVersion: 2, totalRuns: 3, halted: true, haltReason: 'two fails' })
})

test('training: a run lacking its status, and no running list, are said', () => {
  const document = fixture('training-web').document
  const { running, ...rest } = document
  void running
  const read = decodeTraining({ ...rest, recent_runs: [{ id: 'x' }] })
  assert.deepEqual(read.missing, ['running', 'recent_runs[0].status'])
})

test('ledger: each backend’s versions, the active one, the gate', () => {
  const read = decodeLedger(fixture('ledger-web').document)
  assert.deepEqual(read.missing, [])
  assert.equal(read.value.ledgers.length, 1)
  const ledger = read.value.ledgers[0]
  assert.equal(ledger.backend, 'tuned')
  assert.equal(ledger.active, 2)
  assert.deepEqual(ledger.versions[1], { version: 2, run: '20261208-055936', promotedAt: '2026-12-08T05:59:36Z', evalScore: 1, evalPassed: true, pruned: false })
  assert.deepEqual(decodeLedger(fixture('ledger-fresh').document).value.ledgers, [])
})

test('ledger: a version naming no weights is said, as the mod says it', () => {
  const read = decodeLedger({ object: 'list', data: [{ backend_name: 'b', active_version: 1, versions: [{ version: 1, run_id: 'r', promoted_at: 't', pruned_at: 'u' }] }] })
  assert.deepEqual(read.missing, ['data[0].versions[0].gguf_path|mlx_path|adapter_path'])
  assert.equal(read.value.ledgers[0].versions[0].pruned, true)
})

test('graphs: every graph, its size and last build; null last build is never built', () => {
  const read = decodeGraphs(fixture('graphs-web').document)
  assert.deepEqual(read.missing, [])
  assert.deepEqual(read.value.graphs[0], { name: 'ingest', kind: 'named', built: true, nodes: 60, edges: 82, lastBuild: '2026-12-08T05:59:36Z', sources: ['/Users/someone/code/ingest'] })
  const unbuilt = decodeGraphs({ object: 'list', data: [{ name: 'g', kind: 'collection', built: false, nodes: 0, edges: 0, last_build: null, error: 'store locked' }] })
  assert.deepEqual(unbuilt.missing, [])
  assert.equal(unbuilt.value.graphs[0].lastBuild, undefined)
  assert.equal(unbuilt.value.graphs[0].error, 'store locked')
})

test('knowledge: the collection and its records, newest first', () => {
  const read = decodeKnowledge(fixture('knowledge-seven').document)
  assert.deepEqual(read.missing, [])
  assert.equal(read.value.db, 'knowledge')
  assert.equal(read.value.records.length, 7)
  assert.deepEqual(read.value.records[0], {
    id: 'kr-20261208T055943Z-a04361',
    decision: 'Embed the CLI\'s own exported graph page in a sandboxed frame.',
    intent: 'People asked for the graph in a browser rather than a file.',
    status: 'shipped',
    timestamp: '2026-12-08T05:59:43.442896Z',
  })
  assert.deepEqual(decodeKnowledge(fixture('knowledge-fresh').document).value.records, [])
})

test('jobs: the server’s own jobs, as /api/jobs lists them', () => {
  const read = decodeJobs({ jobs: [{ id: 'job-1', name: 'promote', command: '/x/apogee train promote r --as b', state: 'running', exit_code: null, stdout: '', stderr: '' }] })
  assert.deepEqual(read.value.jobs, [{ id: 'job-1', name: 'promote', command: '/x/apogee train promote r --as b', state: 'running' }])
  assert.deepEqual(decodeJobs({}).missing, ['jobs'])
})
