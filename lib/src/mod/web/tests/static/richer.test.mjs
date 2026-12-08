// The richer views (the mod's 3e) over their fixtures: a graph's report and
// stats beside its embedded page, knowledge search with its scores, the
// ledger's timeline in the section's words, the live chart's points; and the
// page's loop opening a graph and searching, an empty question running
// nothing, an older binary or a failure said where the view is.
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { test } from 'node:test'
import { fileURLToPath } from 'node:url'

import { nextRead, outcomeOf } from '../../static/documents/answer.js'
import { decodeReport, decodeStats } from '../../static/documents/graph.js'
import { decodeQuery } from '../../static/documents/query.js'
import { MAX_POINTS, nextLive } from '../../static/live.js'
import { Page } from '../../static/page.js'
import { LIVE_WORDS, liveFace } from '../../static/words/live.js'
import { pageFace } from '../../static/words/sections.js'
import { WORDS } from '../../static/words/words.js'
import { answered, fixture, withDocument } from './support.mjs'

const AT = 1_000_000
const WEB = { version: 'version-release', roles: 'roles-structured', models: 'models-web', training: 'training-web', ledger: 'ledger-web', graphs: 'graphs-web', knowledge: 'knowledge-seven' }

function readsOf(fixtures) {
  const reads = {}
  for (const [name, file] of Object.entries(fixtures)) reads[name] = nextRead({}, outcomeOf(name, typeof file === 'string' ? answered(file) : file), AT)
  return reads
}

function faceOf(extra = {}, fixtures = WEB) {
  return pageFace({ reads: readsOf(fixtures), jobs: {}, reading: false, ...extra }, AT)
}

const section = (face, name) => face.sections.find((one) => one.section === name)

/** A Read of one of the opened graph's or search's rows, from a fixture or answer. */
const readOf = (name, file) => nextRead({}, outcomeOf(name, typeof file === 'string' ? answered(file) : file), AT)

// --- the documents -------------------------------------------------------

test('graph report: its summary, its hubs with their relations, its communities and decisions, read tolerantly', () => {
  const read = decodeReport(fixture('graph-report-ingest').document)
  assert.equal(read.kind, 'read')
  assert.deepEqual(read.missing, [])
  assert.match(read.value.summary, /^Graph "ingest" holds 60 entities and 82 relations\./)
  assert.equal(read.value.hubs.length, 10)
  assert.deepEqual(read.value.hubs[0], { name: 'runner.Runner', type: 'class', degree: 14 })
  assert.deepEqual(read.value.communities, { shown: [], total: 0 })
  assert.deepEqual(read.value.decisions, { shown: [], total: 0 })
  const fuller = decodeReport({
    object: 'graph.report',
    human_summary: 's',
    hubs: { shown: [{ node: { name: 'a', type: 'class' }, degree: { total: 3 } }, { degree: { total: 1 } }] },
    communities: { total: 4, shown: [{ id: 0, size: 12, summary: 'the ingest loop', members: [] }, { id: 1, size: 3, members: [] }] },
    decisions: { total: 1, shown: [{ node: { name: 'kr-1', type: 'decision', status: 'shipped' }, decision: 'Batch the uploads.' }] },
    later: { ignored: true },
  })
  assert.deepEqual(fuller.value.hubs, [{ name: 'a', type: 'class', degree: 3 }])
  assert.deepEqual(fuller.value.communities, { shown: [{ id: 0, size: 12, summary: 'the ingest loop' }, { id: 1, size: 3 }], total: 4 })
  assert.deepEqual(fuller.value.decisions, { shown: [{ name: 'kr-1', status: 'shipped', decision: 'Batch the uploads.' }], total: 1 })
  assert.deepEqual(decodeReport({ object: 'graph.report' }).missing, ['human_summary', 'hubs', 'communities', 'decisions'])
})

test('graph stats: the counts the view says', () => {
  const read = decodeStats(fixture('graph-stats-ingest').document)
  assert.deepEqual(read.value, { nodes: 60, edges: 82, codeFiles: 2, communities: 0, staleFiles: 0 })
  assert.deepEqual(decodeStats({ object: 'graph.stats', nodes: 1 }).missing, ['edges'])
})

test('knowledge query: each match’s record and score, the retriever, never reranked', () => {
  const read = decodeQuery(fixture('knowledge-query-training').document)
  assert.deepEqual(read.missing, [])
  assert.equal(read.value.retriever, 'lexical')
  assert.equal(read.value.reranked, false)
  assert.equal(read.value.matches.length, 1)
  assert.deepEqual(read.value.matches[0], {
    id: 'kr-20261208T055940Z-a58a68',
    decision: 'Cap a local training run at 20 iterations per stage by default.',
    intent: 'Training runs on a laptop must not wake the fans for an hour.',
    status: 'shipped',
    score: 0.8280818028218665,
  })
  assert.deepEqual(decodeQuery({ object: 'knowledge.query', retriever: 'hybrid' }).missing, ['records'])
})

test('the reads’ outcomes: a fresh store’s query is no records, not a failure; 109 is an older binary', () => {
  assert.deepEqual(outcomeOf('knowledge-query', answered('knowledge-query-no-collection')), { kind: 'empty' })
  assert.deepEqual(outcomeOf('graph-report', answered('graph-report-refused-109')), { kind: 'older' })
  assert.match(outcomeOf('graph-stats', answered('graph-stats-missing')).words, /^apogee graph: no graph or collection named 'nope' .* \(exited with status 1\)$/)
  assert.equal(outcomeOf('graph-report', answered('graph-report-ingest')).kind, 'document')
  assert.equal(outcomeOf('knowledge-query', { status: 400, body: { error: 'knowledge-query: question is not one question takes' } }).words, 'knowledge-query: question is not one question takes')
})

// --- the views' words ----------------------------------------------------

test('graphs: each graph offers Open; the opened one offers Close, its frame and its report and stats beside it', () => {
  const closed = section(faceOf(), 'graphs').body
  assert.deepEqual(closed.rows[0].open, { label: 'Open', name: 'ingest', opened: false })
  assert.equal(closed.opened, undefined)
  const graph = { name: 'ingest', report: readOf('graph-report', 'graph-report-ingest'), stats: readOf('graph-stats', 'graph-stats-ingest') }
  const body = section(faceOf({ graph }), 'graphs').body
  assert.deepEqual(body.rows[0].open, { label: 'Close', name: 'ingest', opened: true })
  assert.deepEqual(body.opened.frame, { name: 'ingest', title: 'The graph ingest, as apogee exports it' })
  assert.match(body.opened.report.summary, /^Graph "ingest" holds 60 entities/)
  assert.equal(body.opened.report.facts, '60 entities · 82 relations · 2 code files · 0 communities · nothing stale')
  assert.deepEqual(body.opened.report.hubs.slice(0, 2), ['runner.Runner (class) · 14 relations', 'runner.py (file) · 12 relations'])
  assert.equal(body.opened.report.hubs.length, 5)
  assert.deepEqual(body.opened.report.communities, undefined)
  assert.deepEqual(body.opened.report.decisions, undefined)
})

test('graphs: the opened graph’s communities and decisions, as the report shows them', () => {
  const report = withDocument('graph-report-ingest', {
    ...fixture('graph-report-ingest').document,
    communities: { total: 4, unsummarised: 1, shown: [{ id: 0, size: 12, summary: 'the ingest loop', members: [] }, { id: 1, size: 1, members: [] }] },
    decisions: { total: 1, shown: [{ node: { name: 'kr-1', type: 'decision', status: 'shipped' }, decision: 'Batch the uploads.' }] },
  })
  const graph = { name: 'ingest', report: readOf('graph-report', report), stats: readOf('graph-stats', 'graph-stats-ingest') }
  const opened = section(faceOf({ graph }), 'graphs').body.opened.report
  assert.deepEqual(opened.communities, { title: 'Communities · 2 of 4', rows: ['Community 0 · 12 members: the ingest loop', 'Community 1 · 1 member'] })
  assert.deepEqual(opened.decisions, { title: 'Decisions', rows: ['kr-1 · shipped: Batch the uploads.'] })
})

test('graphs: the opened graph’s report being read, refused by an older binary, or failed, each said in its place', () => {
  const reading = section(faceOf({ graph: { name: 'ingest', report: {}, stats: {} } }), 'graphs').body.opened.report
  assert.equal(reading.summary, 'Reading apogee graph report --graph ingest…')
  assert.equal(reading.facts, undefined)
  const older = section(faceOf({ graph: { name: 'ingest', report: readOf('graph-report', 'graph-report-refused-109'), stats: readOf('graph-stats', 'graph-stats-missing') } }), 'graphs').body.opened.report
  assert.equal(older.summary, undefined)
  assert.deepEqual(older.older, { words: 'This apogee (0.2.4) is too old to report on a graph: it refused graph report.', update: 'Update it with: curl -fsSL https://raw.githubusercontent.com/QuantumCompiler/Apogee/stable/lib/scripts/install.sh | bash' })
  assert.match(older.failure, /^apogee graph: no graph or collection named 'nope'/)
})

test('knowledge: the search’s words, and the design’s sentence on more records restored', () => {
  const knowledge = section(faceOf(), 'knowledge')
  assert.equal(knowledge.body.more, '2 more records in knowledge: search below finds the ones that answer a question.')
  // The box is there whatever the list's read said: search runs its own row.
  assert.deepEqual(section(faceOf({}, { version: 'version-release', knowledge: 'knowledge-no-collection' }), 'knowledge').search, knowledge.search)
  assert.deepEqual(knowledge.search, { label: 'Search the records', hint: 'A question, in your words', button: 'Search', key: '/', asked: undefined })
})

test('knowledge: the top 5 with their scores as the document gives them, best first, and the retriever', () => {
  const search = { question: 'how long may a training run take?', read: readOf('knowledge-query', 'knowledge-query-training') }
  const asked = section(faceOf({ search }), 'knowledge').search.asked
  assert.equal(asked.heading, 'Best first for “how long may a training run take?” · lexical retriever')
  assert.deepEqual(asked.results, [{ id: 'kr-20261208T055940Z-a58a68', score: '0.828', decision: 'Cap a local training run at 20 iterations per stage by default.', intent: 'Training runs on a laptop must not wake the fans for an hour.' }])
  assert.equal(asked.none, undefined)
  const seven = Array.from({ length: 7 }, (_, index) => ({ record: { id: `kr-${index}`, decision: `d${index}`, intent: '', status: 'shipped' }, score: 1 - index / 10 }))
  const many = { question: 'q', read: readOf('knowledge-query', withDocument('knowledge-query-training', { object: 'knowledge.query', retriever: 'hybrid', reranked: false, records: seven })) }
  assert.equal(section(faceOf({ search: many }), 'knowledge').search.asked.results.length, 5)
  const unscored = { question: 'q', read: readOf('knowledge-query', withDocument('knowledge-query-training', { object: 'knowledge.query', retriever: 'lexical', records: [{ record: { id: 'kr-x', decision: 'd', intent: 'i', status: 's' } }] })) }
  assert.equal(section(faceOf({ search: unscored }), 'knowledge').search.asked.results[0].score, '—')
})

test('knowledge: no match, a fresh store, being read, an older binary and a failure, each said under the box', () => {
  const said = (read) => section(faceOf({ search: { question: 'q', read } }), 'knowledge').search.asked
  assert.equal(said(readOf('knowledge-query', withDocument('knowledge-query-training', { object: 'knowledge.query', retriever: 'lexical', reranked: false, records: [] }))).none, 'No record answers that.')
  assert.equal(said(readOf('knowledge-query', 'knowledge-query-no-collection')).none, 'No knowledge records yet.')
  assert.equal(said({}).reading, 'Searching the records for “q”…')
  assert.equal(said({ older: true }).older.words, 'This apogee (0.2.4) is too old to search knowledge: it refused knowledge query.')
  assert.equal(said({ failure: 'apogee knowledge: x (exited with status 1)' }).failure, 'apogee knowledge: x (exited with status 1)')
})

test('ledger: each backend’s versions placed along promoted_at for the timeline, an undated one listed apart', () => {
  const ledger = section(faceOf(), 'ledger').body.ledgers[0]
  assert.deepEqual(
    ledger.versions.map((one) => [one.version, one.run, one.promoted, one.eval, one.active]),
    [
      ['v1', '20261208-055935', '2026-12-08 05:59', '100%', false],
      ['v2', '20261208-055936', '2026-12-08 05:59', '100%', true],
    ],
  )
  assert.deepEqual(ledger.undated, [])
  const document = fixture('ledger-web').document
  const dropped = { ...document, data: [{ ...document.data[0], versions: [document.data[0].versions[1], { ...document.data[0].versions[0], promoted_at: undefined }] }] }
  const body = section(faceOf({}, { ...WEB, ledger: withDocument('ledger-web', JSON.parse(JSON.stringify(dropped))) }), 'ledger')
  assert.deepEqual(
    body.body.ledgers[0].versions.map((one) => one.version),
    ['v2'],
  )
  assert.deepEqual(body.body.ledgers[0].undated, [{ version: 'v1', run: '20261208-055935', words: 'promoted when, not said', eval: 'eval 100%', active: false, pruned: false }])
  assert.equal(body.missing, 'apogee train versions lacked: data[0].versions[1].promoted_at')
})

// --- the live chart --------------------------------------------------------

const PIPE = 'pipe-20261208-123058'

function recordedEvents() {
  const path = join(dirname(fileURLToPath(import.meta.url)), '..', 'fixtures', 'pipeline-attach.jsonl')
  return readFileSync(path, 'utf8')
    .split('\n')
    .filter((line) => line !== '')
    .map((line) => JSON.parse(line))
    .filter((event) => event.type !== 'pipeline_attached')
    .map((event) => ({ kind: 'event', pipeline: PIPE, event }))
}

test('live: a point per iteration the stream sent, per stage, growing as events arrive; afresh for a new pipeline', () => {
  const following = { kind: 'following', pipeline: PIPE, source: 'stream' }
  const events = recordedEvents()
  const midway = events.slice(0, 19).reduce(nextLive, nextLive(undefined, following))
  const early = liveFace(midway)
  assert.equal(early.chart.points.length, midway.points.length)
  assert.ok(early.chart.points.length > 0)
  const whole = events.reduce(nextLive, nextLive(undefined, following))
  const face = liveFace(whole)
  assert.equal(face.chart.points.length, 40)
  assert.equal(face.chart.iterations, 20)
  assert.deepEqual(new Set(face.chart.points.map((point) => point.stage)), new Set([1, 2]))
  assert.deepEqual(face.chart.points[0], { stage: 1, iteration: 1, loss: events.find((event) => event.event.type === 'iteration').event.loss })
  assert.deepEqual(nextLive(whole, { kind: 'following', pipeline: 'pipe-2', source: 'stream' }).points, [])
})

test('live: a long run’s points are thinned past the limit, the first and newest kept', () => {
  let live = nextLive(undefined, { kind: 'following', pipeline: PIPE, source: 'stream' })
  for (let iteration = 1; iteration <= MAX_POINTS * 3; iteration += 1) live = nextLive(live, { kind: 'event', pipeline: PIPE, event: { type: 'iteration', iteration, iterations: MAX_POINTS * 3, loss: 1 / iteration, stage: 1 } })
  assert.ok(live.points.length <= MAX_POINTS)
  assert.equal(live.points[0].iteration, 1)
  assert.equal(live.points.at(-1).iteration, MAX_POINTS * 3)
})

test('live: polled, there is no chart, and its place says why', () => {
  const polled = liveFace(nextLive(undefined, { kind: 'following', pipeline: PIPE, source: 'poll', why: 'older' }))
  assert.equal(polled.chart, undefined)
  assert.equal(polled.note, LIVE_WORDS.older)
  assert.match(LIVE_WORDS.older, /; no chart\.$/)
  const unlogged = liveFace(nextLive(undefined, { kind: 'following', pipeline: PIPE, source: 'poll', why: 'unlogged' }))
  assert.equal(unlogged.chart, undefined)
  assert.match(unlogged.note, /; no chart\.$/)
})

// --- the loop ---------------------------------------------------------------

function standIn(answers = {}) {
  const log = []
  return {
    log,
    answers,
    read: async (name, params) => {
      log.push(params === undefined ? name : `${name} ${JSON.stringify(params)}`)
      await new Promise((resolve) => setImmediate(resolve))
      const answer = answers[name]
      return typeof answer === 'function' ? answer(params) : (answer ?? answered(WEB[name] ?? 'version-release'))
    },
    jobs: async () => ({ status: 200, body: { jobs: [] } }),
  }
}

const pageOver = (server) => new Page({ read: server.read, jobs: server.jobs, now: () => AT, isVisible: () => true })

test('opening a graph reads its report, then its stats, by name; closing it forgets them; Read again reads them again', async () => {
  const server = standIn({ 'graph-report': answered('graph-report-ingest'), 'graph-stats': answered('graph-stats-ingest') })
  const page = pageOver(server)
  await page.readAll()
  server.log.length = 0
  await page.openGraph('ingest')
  assert.deepEqual(server.log, ['graph-report {"graph":"ingest"}', 'graph-stats {"graph":"ingest"}'])
  const opened = section(page.face(), 'graphs').body.opened
  assert.equal(opened.frame.name, 'ingest')
  assert.equal(opened.report.facts, '60 entities · 82 relations · 2 code files · 0 communities · nothing stale')
  server.log.length = 0
  await page.readAll()
  assert.deepEqual(server.log.slice(-2), ['graph-report {"graph":"ingest"}', 'graph-stats {"graph":"ingest"}'])
  page.closeGraph()
  assert.equal(section(page.face(), 'graphs').body.opened, undefined)
})

test('a graph closed or another opened before its reads end keeps nothing of them', async () => {
  const server = standIn({ 'graph-report': answered('graph-report-ingest'), 'graph-stats': answered('graph-stats-ingest') })
  const page = pageOver(server)
  const first = page.openGraph('ingest')
  const second = page.openGraph('other')
  await Promise.all([first, second])
  assert.equal(page.state.graph.name, 'other')
  page.closeGraph()
  await page.openGraph('ingest')
  assert.equal(page.state.graph.name, 'ingest')
})

test('a question runs the knowledge-query row with it, trimmed; an empty question runs nothing', async () => {
  const server = standIn({ 'knowledge-query': answered('knowledge-query-training') })
  const page = pageOver(server)
  assert.equal(await page.search('   '), false)
  assert.equal(await page.search(''), false)
  assert.deepEqual(server.log, [])
  assert.equal(section(page.face(), 'knowledge').search.asked, undefined)
  await page.search('  how long may a training run take?  ')
  assert.deepEqual(server.log, ['knowledge-query {"question":"how long may a training run take?"}'])
  assert.equal(page.state.search.read.good.value.matches.length, 1)
})

test('an older binary’s or a failed graph read leaves the rest of the page as it was', async () => {
  const server = standIn({ 'graph-report': answered('graph-report-refused-109'), 'graph-stats': () => ({ error: 'Failed to fetch' }) })
  const page = pageOver(server)
  await page.readAll()
  await page.openGraph('ingest')
  const report = section(page.face(), 'graphs').body.opened.report
  assert.equal(report.older.words, 'This apogee (0.2.4) is too old to report on a graph: it refused graph report.')
  assert.equal(report.failure, 'the page could not reach its server: Failed to fetch')
  assert.ok(page.face().sections.every((one) => one.state.case === 'shown'))
  assert.equal(WORDS.noMatch, 'No record answers that.')
})
