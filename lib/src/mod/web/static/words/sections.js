// The page's words as views: the reads' state in, the header and each
// section out, ported from design 2a's WebPageViewModel.face() (and, where
// the design is silent, the mod's src/presentation/pane/words.ts). Pure: no
// DOM, no clock of its own (`now` is given), so node tests it.
//
// The state: `{reads: {<read>: Read}, jobs: Read, reading}`, each Read as
// documents/answer.js's nextRead leaves it; since 3c also `live` (live.js's
// view of the followed pipeline) and `actions` (actions.js's state, with
// `busy`, the action running now): Promote on a run, Roll back on a ledger,
// the dialog and the outcome.
import { DOING, LABELS, isPromotable, promoteTargets, rollbackTarget } from '../actions.js'
import { UNCONFIGURED } from '../documents/models.js'
import { liveFace } from './live.js'
import { NEWEST_RECORDS, READ_AGAIN_KEY, READ_WORDS, SECTIONS, SINCE, WORDS, ageText, plural, stamp } from './words.js'

/** The whole page: `{header, sections: [{section, title, key, read, state, body?, missing?}], confirm?, outcome?}`. */
export function pageFace(state, now) {
  const reads = state.reads ?? {}
  const version = reads.version?.good?.value
  const actions = state.actions ?? {}
  const acts = { busy: actions.busy, targets: promoteTargets(reads.models?.good?.value), live: state.live, running: actions.running }
  return {
    header: headerFace(reads.version, version, state.reading === true),
    confirm: confirmFace(actions.confirm),
    outcome: actions.outcome,
    sections: SECTIONS.map((each) => {
      const read = each.section === 'jobs' ? state.jobs : reads[each.read]
      const words = each.read === undefined ? undefined : `apogee ${READ_WORDS[each.read].join(' ')}`
      const sectionState = stateOf(each, read ?? {}, words ?? 'the server’s jobs', version, now)
      const face = { section: each.section, title: each.title, key: each.key, read: words, state: sectionState }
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
      versions: ledger.versions.map((version) => ({
        version: `v${version.version ?? '?'}`,
        run: version.run,
        promoted: stamp(version.promotedAt),
        eval: version.evalScore === undefined ? 'not gated' : `${Math.round(version.evalScore * 100)}%${version.evalPassed === false ? ', failed' : ''}`,
        active: version.version !== undefined && version.version === ledger.active,
        pruned: version.pruned,
      })),
    })),
    empty: value.ledgers.length === 0 ? WORDS.noLedger : undefined,
  }
}

function graphsBody(value) {
  const rows = value.graphs.map((graph) => {
    const kind = graph.kind === 'collection' ? 'a collection’s graph' : 'named'
    if (graph.error !== undefined) return { name: graph.name, words: `${kind} · unreadable: ${graph.error}` }
    const size = `${plural(graph.nodes ?? 0, 'entity', 'entities')} · ${plural(graph.edges ?? 0, 'relation')}`
    const built = graph.lastBuild === undefined ? 'never built' : `built ${stamp(graph.lastBuild)}`
    return { name: graph.name, words: [kind, size, built, ...(graph.sources.length === 0 ? [] : [graph.sources.join(', ')])].join(' · ') }
  })
  return { rows, empty: rows.length === 0 ? WORDS.noGraphs : undefined }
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
