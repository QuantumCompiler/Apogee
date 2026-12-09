// The page's words as views: the reads' state in, the header and each
// section out, ported from design 2a's WebPageViewModel.face() (and, where
// the design is silent, the mod's src/presentation/pane/words.ts). Pure: no
// DOM, no clock of its own (`now` is given), so node tests it.
//
// The state: `{reads: {<read>: Read}, jobs: Read, reading}`, each Read as
// documents/answer.js's nextRead leaves it; since 3c also `live` (live.js's
// view of the followed pipeline) and `actions` (actions.js's state, with
// `busy`, the action running now): Promote on a run, Roll back on a ledger,
// the dialog and the outcome. Since 3e also `graph` (the graph opened: its
// name and its report's and stats' Reads) and `search` (the question asked
// and its Read): the graph view and knowledge search, and the ledger's
// versions placed for its timeline.
import { DOING, LABELS, isPromotable, promoteTargets, rollbackTarget } from '../actions.js'
import { placeVersions } from '../charts/timeline.js'
import { UNCONFIGURED } from '../documents/models.js'
import { liveFace } from './live.js'
import { HUBS_SHOWN, NEWEST_RECORDS, READ_AGAIN_KEY, READ_WORDS, SEARCH_KEY, SECTIONS, SINCE, WORDS, ageText, plural, stamp } from './words.js'

/** The whole page: `{header, sections: [{section, title, key, read, state, body?, missing?, search?}], confirm?, outcome?}`; Knowledge's `search` whatever its list's read said. */
export function pageFace(state, now) {
  const reads = state.reads ?? {}
  const version = reads.version?.good?.value
  const actions = state.actions ?? {}
  const acts = { busy: actions.busy, targets: promoteTargets(reads.models?.good?.value), live: state.live, running: actions.running, graph: state.graph, version, now }
  return {
    header: headerFace(reads.version, version, state.reading === true),
    confirm: confirmFace(actions.confirm),
    outcome: actions.outcome,
    sections: SECTIONS.map((each) => {
      const read = each.section === 'jobs' ? state.jobs : reads[each.read]
      const words = each.read === undefined ? undefined : `apogee ${READ_WORDS[each.read].join(' ')}`
      const sectionState = stateOf(each, read ?? {}, words ?? 'the server’s jobs', version, now)
      const face = { section: each.section, title: each.title, key: each.key, read: words, state: sectionState, ...(each.section === 'knowledge' ? { search: searchFace(state.search, version, now) } : {}) }
      if (sectionState.case !== 'shown') return face
      const missing = read?.good?.missing ?? []
      return {
        ...face,
        body: BODIES[each.section](read?.good?.value, reads, acts),
        missing: missing.length === 0 ? undefined : WORDS.lacked(words ?? 'the server’s jobs', missing),
      }
    }),
  }
}

function headerFace(read, version, reading) {
  const words =
    version === undefined
      ? (read?.failure ?? WORDS.reading('apogee version'))
      : `Apogee ${version.version} · ${version.channel === undefined ? 'its channel not said' : `${version.channel} channel`}`
  return { title: WORDS.title, version: words, build: version?.build ?? '', readAgain: reading ? WORDS.readingNow : WORDS.readAgain, reading, keys: READ_AGAIN_KEY }
}

/** A section's state: being read, shown (with the stale lead after a later failure), failed, or the binary too old. */
function stateOf(each, read, words, version, now) {
  if (read.older) {
    const release = each.section === 'graphs' ? SINCE.graphs : undefined
    const doing = each.section === 'graphs' ? 'list graphs' : `read ${each.section}`
    return { case: 'older', words: WORDS.older(doing, READ_WORDS[each.read].join(' '), release, version?.version ?? 'this one'), update: WORDS.update(version?.channel) }
  }
  if (read.good) return read.failure === undefined ? { case: 'shown' } : { case: 'shown', stale: `${WORDS.staleLead(ageText(now - read.good.at))} ${read.failure}` }
  if (read.empty) return { case: 'shown' }
  if (read.failure !== undefined) return { case: 'failed', words: read.failure }
  return { case: 'reading', words: WORDS.reading(words) }
}

const BODIES = {
  jobs: jobsBody,
  roles: rolesBody,
  models: modelsBody,
  training: trainingBody,
  ledger: ledgerBody,
  graphs: graphsBody,
  knowledge: knowledgeBody,
}

/** The dialog's face: what the command does, Promote's pick, the server's command (or why there is none yet). */
function confirmFace(confirm) {
  if (confirm === undefined) return undefined
  return {
    kind: confirm.kind,
    title: confirm.title,
    does: confirm.does,
    pick: confirm.kind === 'promote' ? { label: WORDS.promoteTo, options: confirm.options, chosen: confirm.backend } : undefined,
    runsExactly: WORDS.runsExactly,
    command: confirm.command ?? confirm.failure ?? WORDS.planning,
    planned: confirm.command !== undefined,
    failed: confirm.failure !== undefined,
    runLabel: WORDS.runIt,
    cancelLabel: WORDS.cancel,
  }
}

/** An action's button: its label, or, while one runs, which one (a press then is refused saying so). */
function actFace(kind, busy, extra) {
  return { kind, label: busy === undefined ? LABELS[kind] : WORDS.busyLabel(busy.what), busy: busy !== undefined, ...extra }
}

/** The server's running jobs (this page's action until the server lists it), the followed pipeline, then the runs train status says are training. */
function jobsBody(value, reads, acts) {
  const rows = (value?.jobs ?? []).filter((job) => job.state === 'running').map((job) => ({ what: DOING[job.name] ?? job.name, command: job.command }))
  const mine = acts.running
  if (mine !== undefined && !rows.some((row) => row.command === mine.command)) rows.unshift({ what: DOING[mine.kind], command: mine.command })
  const live = acts.live
  if (live !== undefined && live.source === 'stream' && live.ended === undefined) rows.push({ what: `Following ${live.pipeline}`, command: `apogee train pipeline attach ${live.pipeline} --output-format stream-json` })
  for (const id of reads.training?.good?.value.running ?? []) rows.push({ what: 'Training', command: id })
  return { rows, empty: rows.length === 0 ? WORDS.noJobs : undefined }
}

function rolesBody(value) {
  if (value.roles === undefined) {
    return { lead: WORDS.rolesTextual, textual: true, rows: value.fields.map((field) => ({ role: field.field, backend: field.value, from: '' })) }
  }
  return {
    lead: undefined,
    textual: false,
    rows: value.roles.map((role) => ({
      role: role.role,
      backend: role.backend ?? 'not set',
      from: role.backend === undefined ? (role.helper ? 'runs on the chat’s backend once one is set' : '') : role.from === 'default' ? 'via models.default' : `via ${role.from}`,
    })),
  }
}

function modelsBody(value) {
  const row = (each) => {
    const stored = each.backend === UNCONFIGURED
    return {
      name: stored ? each.model : each.backend,
      type: stored ? `stored ${each.format ?? each.group}` : each.backendType,
      model: stored ? (each.note ?? '') : each.model,
      state: each.state,
      note: stored ? undefined : each.note,
    }
  }
  const groups = [
    { title: 'Local', rows: value.rows.filter((each) => each.section === 'local' && each.group !== 'other').map(row) },
    { title: 'Cloud', rows: value.rows.filter((each) => each.section === 'cloud').map(row) },
    { title: 'Other', rows: value.rows.filter((each) => each.section !== 'cloud' && each.group === 'other').map(row) },
  ].filter((group) => group.rows.length > 0)
  return { groups, empty: groups.length === 0 ? WORDS.noModels : undefined }
}

function trainingBody(status, reads, acts) {
  const latest = status.latestPipeline
  const cycle = status.cycle
  const nothing = status.runs === 0 && status.pipelines === 0 && cycle === undefined
  return {
    summary: `${plural(status.runs, 'run')} · ${plural(status.pipelines, 'pipeline')} · ${status.running.length === 0 ? 'nothing training' : `${plural(status.running.length, 'run')} training`}`,
    pipeline:
      latest === undefined
        ? undefined
        : `Latest pipeline ${latest.id} (${latest.specName}): ${latest.status}, ${latest.passed} of ${plural(latest.stages, 'stage')} passed${latest.completedAt === undefined ? '' : `, finished ${stamp(latest.completedAt)}`}`,
    cycle: cycle === undefined ? WORDS.noCycle : `The cycle on ${cycle.backend}: anchor v${cycle.anchorVersion}, ${plural(cycle.totalRuns, 'pass', 'passes')}${cycle.halted ? `, halted: ${cycle.haltReason}` : ''}`,
    recent: status.recent.map((run) => ({
      id: run.id,
      words: [
        run.status,
        run.method || undefined,
        run.iterations === undefined ? undefined : `${run.iterations} iterations`,
        run.finalLoss === undefined ? undefined : `loss ${run.finalLoss}`,
        run.evalPassed === undefined ? undefined : run.evalPassed ? 'gate passed' : 'gate failed',
        run.finishedAt ? stamp(run.finishedAt) : undefined,
      ]
        .filter((part) => part !== undefined)
        .join(' · '),
      promote: isPromotable(run) && acts.targets.length > 0 ? actFace('promote', acts.busy, { run: run.id, targets: acts.targets }) : undefined,
    })),
    live: liveFace(acts.live),
    empty: nothing && acts.live === undefined ? WORDS.noTraining : undefined,
  }
}

function ledgerBody(value, reads, acts) {
  return {
    ledgers: value.ledgers.map((ledger) => ({
      backend: ledger.backend,
      rollBack: rollbackTarget(ledger) === undefined ? undefined : actFace('rollback', acts.busy, { backend: ledger.backend, active: ledger.active, below: rollbackTarget(ledger) }),
      ...timelineOf(ledger),
    })),
    empty: value.ledgers.length === 0 ? WORDS.noLedger : undefined,
  }
}

/**
 * A ledger's versions as its timeline draws them (3e): `versions`, those with
 * a date in the order promoted (charts/timeline.js's placeVersions), and
 * `undated`, those whose `promoted_at` is missing, listed apart.
 */
function timelineOf(ledger) {
  const versions = ledger.versions.map((version) => ({
    version: `v${version.version ?? '?'}`,
    number: version.version,
    run: version.run,
    promotedAt: version.promotedAt,
    promoted: stamp(version.promotedAt),
    eval: version.evalScore === undefined ? 'not gated' : `${Math.round(version.evalScore * 100)}%${version.evalPassed === false ? ', failed' : ''}`,
    active: version.version !== undefined && version.version === ledger.active,
    pruned: version.pruned,
  }))
  const { placed, undated } = placeVersions(versions)
  return {
    versions: placed,
    undated: undated.map((one) => ({ version: one.version, run: one.run, words: WORDS.undated, eval: one.pruned ? 'pruned' : `eval ${one.eval}`, active: one.active, pruned: one.pruned })),
  }
}

/** Each graph with Open (Close on the opened one), and the opened graph's view (3e): its frame, its report and stats. */
function graphsBody(value, reads, acts) {
  const opened = acts.graph
  const rows = value.graphs.map((graph) => {
    const kind = graph.kind === 'collection' ? 'a collection’s graph' : 'named'
    const open = { label: opened?.name === graph.name ? WORDS.close : WORDS.open, name: graph.name, opened: opened?.name === graph.name }
    if (graph.error !== undefined) return { name: graph.name, words: `${kind} · unreadable: ${graph.error}`, open }
    const size = `${plural(graph.nodes ?? 0, 'entity', 'entities')} · ${plural(graph.edges ?? 0, 'relation')}`
    const built = graph.lastBuild === undefined ? 'never built' : `built ${stamp(graph.lastBuild)}`
    return { name: graph.name, words: [kind, size, built, ...(graph.sources.length === 0 ? [] : [graph.sources.join(', ')])].join(' · '), open }
  })
  return {
    rows,
    empty: rows.length === 0 ? WORDS.noGraphs : undefined,
    opened: opened === undefined ? undefined : { frame: { name: opened.name, title: WORDS.graphFrameTitle(opened.name) }, report: reportFace(opened, acts.version, acts.now) },
  }
}

/** A read's failure, with the stale lead when a good reading is kept beside it. */
function failureOf(read, now) {
  if (read.failure === undefined) return undefined
  return read.good === undefined ? read.failure : `${WORDS.staleLead(ageText(now - read.good.at))} ${read.failure}`
}

/** The opened graph's report and stats as design 2a words them: the summary, the facts, the busiest entities; the communities and decisions the report shows. */
function reportFace(graph, version, now) {
  const report = graph.report ?? {}
  const stats = graph.stats ?? {}
  const value = report.good?.value
  const counts = stats.good?.value
  const olderOf = (read, doing, words) => (read.older ? { words: WORDS.older(doing, words, undefined, version?.version ?? 'this one'), update: WORDS.update(version?.channel) } : undefined)
  const failure = [failureOf(report, now), failureOf(stats, now)].filter((one) => one !== undefined).join(' ')
  const facts =
    counts === undefined
      ? undefined
      : [
          plural(counts.nodes ?? 0, 'entity', 'entities'),
          plural(counts.edges ?? 0, 'relation'),
          counts.codeFiles === undefined ? undefined : plural(counts.codeFiles, 'code file'),
          counts.communities === undefined ? undefined : plural(counts.communities, 'community', 'communities'),
          counts.staleFiles === undefined ? undefined : counts.staleFiles === 0 ? 'nothing stale' : plural(counts.staleFiles, 'stale file'),
        ]
          .filter((part) => part !== undefined)
          .join(' · ')
  const pending = report.good === undefined && report.older !== true && report.failure === undefined
  const communities = value?.communities
  const decisions = value?.decisions
  return {
    summary: value !== undefined ? value.summary || undefined : pending ? WORDS.reading(`apogee graph report --graph ${graph.name}`) : undefined,
    older: olderOf(report, 'report on a graph', 'graph report') ?? olderOf(stats, 'read a graph’s stats', 'graph stats'),
    failure: failure === '' ? undefined : failure,
    facts,
    hubs: (value?.hubs ?? []).slice(0, HUBS_SHOWN).map((hub) => `${hub.name} (${hub.type}) · ${plural(hub.degree, 'relation')}`),
    communities:
      communities === undefined || communities.shown.length === 0
        ? undefined
        : {
            title: communities.total > communities.shown.length ? `Communities · ${communities.shown.length} of ${communities.total}` : 'Communities',
            rows: communities.shown.map((one) => `Community ${one.id} · ${plural(one.size, 'member')}${one.summary === undefined ? '' : `: ${one.summary}`}`),
          },
    decisions:
      decisions === undefined || decisions.shown.length === 0
        ? undefined
        : {
            title: decisions.total > decisions.shown.length ? `Decisions · ${decisions.shown.length} of ${decisions.total}` : 'Decisions',
            rows: decisions.shown.map((one) => `${one.name}${one.status === '' ? '' : ` · ${one.status}`}${one.decision === '' ? '' : `: ${one.decision}`}`),
          },
  }
}

/**
 * Knowledge's search (3e; design 2a's knowledgeFace().search): the box's
 * words, then what the last question asked: being read, its top 5 best first
 * with their scores to three places, the retriever, no match, a fresh store,
 * an older binary or the CLI's words.
 */
function searchFace(search, version, now) {
  const words = { label: WORDS.searchLabel, hint: WORDS.searchHint, button: WORDS.searchButton, key: SEARCH_KEY }
  if (search === undefined) return { ...words, asked: undefined }
  const read = search.read ?? {}
  const answer = read.good?.value
  const retriever = answer === undefined || answer.retriever === '' ? undefined : `${answer.retriever} retriever${answer.reranked ? ', reranked' : ''}`
  const asked = {
    question: search.question,
    heading: answer === undefined ? undefined : WORDS.bestFirst(search.question, retriever),
    reading: read.good === undefined && !read.older && !read.empty && read.failure === undefined ? WORDS.searching(search.question) : undefined,
    results: (answer?.matches ?? []).slice(0, NEWEST_RECORDS).map((match) => ({ id: match.id, score: match.score === undefined ? '—' : match.score.toFixed(3), decision: match.decision, intent: match.intent })),
    none: read.empty ? WORDS.noRecords : answer !== undefined && answer.matches.length === 0 ? WORDS.noMatch : undefined,
    older: read.older ? { words: WORDS.older('search knowledge', 'knowledge query', undefined, version?.version ?? 'this one'), update: WORDS.update(version?.channel) } : undefined,
    failure: failureOf(read, now),
  }
  return { ...words, asked }
}

/** The newest records and how many more; an empty store (65a's list, or the sentence before it) says no records yet. */
function knowledgeBody(value) {
  const records = value?.records ?? []
  return {
    rows: records.slice(0, NEWEST_RECORDS).map((record) => ({ id: record.id, decision: record.decision, intent: record.intent, status: record.status, when: stamp(record.timestamp) })),
    more: records.length > NEWEST_RECORDS ? WORDS.moreRecords(records.length - NEWEST_RECORDS, value.db || 'knowledge') : undefined,
    empty: records.length === 0 ? WORDS.noRecords : undefined,
  }
}
