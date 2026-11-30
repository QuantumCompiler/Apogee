// The `/apogee` set's words: each document formatted as the person reads it
// (the item's recorded default, "the command's own document, formatted"),
// every value from the document and nothing invented; a field the document
// lacked is said under it.
import type { ApogeeToolsState } from '../../../types'
import type { CheckReport } from '../../data/documents/check'
import type { GraphList, GraphRow } from '../../data/documents/graphs'
import type { KnowledgeAnswer, KnowledgeRecord } from '../../data/documents/knowledge'
import type { ModelsList } from '../../data/documents/models'
import type { TrainStatus } from '../../data/documents/training'
import { isOlderBinary } from '../../business/client/client'
import type { FoundBinary, Read } from '../../business/client/client'
import { GRAPH_AND_KNOWLEDGE_READS_SINCE, USAGE } from '../../business/commands/plan'
import type { ReadDone } from '../../business/commands/reads'
import { DEV_INSTALL_LINE, INSTALL_LINE } from '../../infrastructure/discovery/discovery'

/** The set, one line a word, as `/apogee` with nothing after it lists it. */
export function usageText(): string {
  const width = Math.max(...USAGE.map(one => one.words.length)) + 8

  return USAGE.map(one => `/apogee ${one.words}`.padEnd(width) + one.does).join('\n')
}

/** Which binary the mod drives, where, on which channel, and the places passed over. */
export function binaryText(binary: FoundBinary): string {
  const channel = binary.channel === undefined ? 'its channel not said' : `${binary.channel} channel`
  const lines = [`Apogee ${binary.version} at ${binary.path} (${channel})`]
  if (binary.skipped.length > 0) {
    lines.push(`Passed over: ${binary.skipped.map(place => `${place.path} (${place.reason})`).join(', ')}`)
  }

  return lines.join('\n')
}

/** What Claude was given: the served tools and apogee_complete, or why not. */
export function toolsText(tools: ApogeeToolsState): string {
  const served =
    tools.served.length === 0 && tools.servedRefusal !== undefined
      ? `Apogee's served tools: none registered: ${tools.servedRefusal}`
      : `Apogee's served tools: ${tools.served.length} registered (mcp__apogee__<name>, each call one run of apogee mcp serve)${tools.servedRefusal === undefined ? '' : `; ${tools.servedRefusal}`}`
  const complete =
    tools.complete === undefined
      ? `apogee_complete: not offered: ${tools.completeRefusal ?? 'not looked at yet'}`
      : `apogee_complete: on ${tools.complete.backends.map(one => `${one.name} (${one.isBoundUnsaid === true ? 'its own bound, ' : ''}at most ${one.maxTokens} tokens)`).join(', ')}, by ${tools.complete.plumbing === 'served' ? "Apogee's served complete" : 'the one-shot apogee complete'}; local and unmetered`

  return `${served}\n${complete}`
}

/**
 * A read of the set, done: its document formatted, or the command and why it
 * gave none -- for the graph and knowledge reads on a binary that predates
 * them, that it is too old and how to update it.
 */
export function readText(done: ReadDone, binary: FoundBinary, shown: string): string {
  if (done.document.kind === 'failed') {
    const older = done.read === 'graphs' ? GRAPHS_OLDER : done.read === 'knowledge' ? QUERY_OLDER : undefined

    return older !== undefined && isOlderBinary(done.document) ? olderBinaryText(binary, older) : failureText(shown, done.document)
  }

  return withMissing(bodyOf(done), done.document.missing)
}

function bodyOf(done: ReadDone): string {
  if (done.document.kind === 'failed') return ''
  if (done.read === 'check') return checkText(done.document.value)
  if (done.read === 'models') return modelsText(done.document.value)
  if (done.read === 'graphs') return graphsText(done.document.value)
  if (done.read === 'knowledge') return knowledgeText(done.question, done.document.value)

  return trainText(done.document.value)
}

/** A read a binary can be too old for: what it does, its words, and the release they came with where that is known. */
export type OlderRead = { doing: string; words: string; since?: string }

/** `graph list`, the CLI's 58b. */
export const GRAPHS_OLDER: OlderRead = { doing: 'list graphs', words: 'graph list --output-format json', since: GRAPH_AND_KNOWLEDGE_READS_SINCE }

/** `knowledge query`'s document, the CLI's 58b. */
export const QUERY_OLDER: OlderRead = { doing: 'answer from the knowledge records', words: 'knowledge query --output-format json', since: GRAPH_AND_KNOWLEDGE_READS_SINCE }

/** `knowledge list`'s document, far older than 58b (37c), named without a release. */
export const RECORDS_OLDER: OlderRead = { doing: 'list the knowledge records', words: 'knowledge list --output-format json' }

/** A binary that refused a read's words: too old for it, and how to update it. */
export function olderBinaryText(binary: FoundBinary, older: OlderRead): string {
  const why = older.since === undefined ? `this binary refused ${older.words}` : `${older.words} came with Apogee ${older.since}, and this binary refused it`

  return `Apogee ${binary.version} at ${binary.path} is too old to ${older.doing}: ${why}. Update it with: ${updateLine(binary)}`
}

/**
 * How to update the binary: its channel's install, as it reported the channel
 * (else the place it was found at). The release channel's is the README's
 * one-liner, never `apogee update`, which a binary this old does not have.
 */
export function updateLine(binary: FoundBinary): string {
  const channel = binary.channel ?? (binary.source === 'dev' || binary.source === 'test' ? binary.source : 'release')
  if (channel === 'dev') return DEV_INSTALL_LINE
  if (channel === 'test') return 'make -C lib/src/cli install MODE=test'

  return INSTALL_LINE
}

/** `graph list`, one graph a line: every graph, with its kind and size. */
function graphsText(list: GraphList): string {
  const header = `apogee graph list: ${count(list.graphs.length, 'graph')}`
  if (list.graphs.length === 0) {
    return `${header}\n\nNo graph yet: none is configured, and no collection holds one.`
  }

  return [header, ...list.graphs.map(graph => `  ${graphText(graph)}`)].join('\n')
}

/**
 * One graph as `/apogee graphs` and the pane say it: its name, its kind and
 * its size -- or that it is not built, or why its store could not be read --
 * and its last build where it has one.
 */
export function graphText(graph: GraphRow): string {
  const size =
    graph.error !== undefined
      ? `unreadable: ${graph.error}`
      : graph.isBuilt === false
        ? 'not built'
        : `${counted(graph.nodes, 'node')}, ${counted(graph.edges, 'edge')}${graph.lastBuild === undefined ? '' : ` · last built ${graph.lastBuild}`}`

  return [graph.name, graph.kind === '' ? '(kind not said)' : graph.kind, size].join(' · ')
}

/** `knowledge query`: the records that answer the question, best first, as the document ranks them. */
function knowledgeText(question: string, answer: KnowledgeAnswer): string {
  const how = `${answer.retriever === '' ? 'retriever not said' : answer.retriever}${answer.isReranked === true ? ', reranked' : ''}`
  const lines = [`apogee knowledge query: ${count(answer.records.length, 'record')} in ${answer.db} for "${question}" (${how})`, ...answer.notes.map(note => `  Note: ${note}`)]
  if (answer.records.length === 0) {
    return `${lines.join('\n')}\n\nNo record answers it.`
  }
  for (const found of answer.records) {
    lines.push(`  ${recordText(found.record)}${found.score === undefined ? '' : ` · score ${found.score.toFixed(4)}`}`)
    lines.push(`    ${found.record.intent}`)
    const link = found.record.link === '' ? '' : `-> ${found.record.link}`
    if (found.record.decision !== '') lines.push(`    Decision: ${found.record.decision}${link === '' ? '' : ` ${link}`}`)
    else if (link !== '') lines.push(`    ${link}`)
  }

  return lines.join('\n')
}

/** One record's heading, as `/apogee knowledge` and the pane say it: its id, its branch, its discipline, and when it was captured. */
export function recordText(record: KnowledgeRecord): string {
  return [record.id, record.status === '' ? '(branch not said)' : record.status, record.discipline === '' ? '-' : record.discipline, `captured ${record.timestamp}`].join(' · ')
}

/** A count the document may lack: `?` and the plural where it did. */
function counted(n: number | undefined, noun: string): string {
  return n === undefined ? `? ${noun}s` : count(n, noun)
}

/** Why a command gave no document: it did not run, or answered none. */
export function failureText(shown: string, failed: Extract<Read<unknown>, { kind: 'failed' }>): string {
  return failed.stage === 'run' ? `${shown} could not run: ${failed.reason}` : `${shown} answered no document: ${failed.reason}`
}

/** `text`, then the fields the document lacked, when it lacked any. */
export function withMissing(text: string, missing: readonly string[]): string {
  return missing.length === 0 ? text : `${text}\n\nThe document lacked: ${missing.join(', ')}`
}

function checkText(report: CheckReport): string {
  const failures = report.failures ?? report.rows.filter(row => row.status === 'fail').length
  const warnings = report.warnings ?? report.rows.filter(row => row.status === 'warn').length
  const sections = new Map<string, string[]>()
  for (const row of report.rows) {
    const lines = sections.get(row.section) ?? []
    lines.push(`  ${mark(row.status).padEnd(4)}  ${row.name}${row.detail === '' ? '' : `: ${row.detail}`}`)
    if (row.remedy !== undefined) {
      lines.push(`        fix: ${row.remedy}`)
    }
    sections.set(row.section, lines)
  }
  const blocks = [...sections].map(([section, lines]) => [section === '' ? '(no section)' : section, ...lines].join('\n'))

  return [`apogee check: ${count(failures, 'failure')}, ${count(warnings, 'warning')}`, ...blocks].join('\n\n')
}

function mark(status: string): string {
  if (status === 'fail') return 'FAIL'
  if (status === 'skipped') return 'skip'

  return status === '' ? '?' : status
}

function modelsText(list: ModelsList): string {
  const header = `apogee models list: ${count(list.rows.length, 'row')}`
  if (list.rows.length === 0) {
    return `${header}\n\nNo backends configured and no models stored.`
  }
  const cells = list.rows.map(row => [row.backend, row.backendType, row.model === '' ? '-' : row.model, row.state])
  const widths = [0, 1, 2].map(column => Math.max(...cells.map(cell => (cell[column] ?? '').length)))
  const line = (cell: readonly string[]): string =>
    `  ${cell
      .slice(0, 3)
      .map((one, column) => one.padEnd(widths[column] ?? 0))
      .join('  ')}  ${cell[3] ?? ''}`
  const sections = new Map<string, string[]>()
  list.rows.forEach((row, index) => {
    const title = row.section === 'local' ? 'Local' : row.section === 'cloud' ? 'Cloud' : 'Other'
    const lines = sections.get(title) ?? []
    lines.push(line(cells[index] ?? []))
    if (row.note !== undefined) {
      lines.push(`    note: ${row.note}`)
    }
    sections.set(title, lines)
  })
  const order = ['Local', 'Cloud', 'Other'].filter(title => sections.has(title))

  return [header, ...order.map(title => [title, ...(sections.get(title) ?? [])].join('\n'))].join('\n\n')
}

/**
 * The training status's headline lines, as `/apogee train status` and the
 * pane both say them: what runs, the newest pipeline, the cycle (each only
 * where the document has it). A history that could not be read is said in
 * the CLI's words, never drawn as none; a lock a dead pass left is said once,
 * as the cycle's state or on its own line, as `train status` says it
 * (train.cpp), less the process id the document does not carry.
 */
export function trainingLines(status: TrainStatus): string[] {
  const lines = [status.running.length === 0 ? 'Running: none' : `Running: ${count(status.running.length, 'run')} (${status.running.join(', ')})`]
  const pipeline = status.latestPipeline
  if (pipeline !== undefined) {
    const of = pipeline.stages === undefined ? '' : `, ${pipeline.passed ?? 0} of ${pipeline.stages} stages passed`
    lines.push(`Pipeline: ${pipeline.id} ${pipeline.status ?? '(status not said)'} (${pipeline.specName ?? 'unnamed'}${of})`)
  }
  const lock = status.staleLock === undefined ? undefined : `stopped -- cycle.lock is left; remove ${status.staleLock} to run again`
  let isLockSaid = false
  if (status.cycle !== undefined) {
    const state =
      status.cycle.isHalted === true
        ? `halted${status.cycle.haltReason ? `: ${status.cycle.haltReason}` : ''}`
        : status.isCycleActive === true
          ? 'a pass running'
          : (lock ?? 'at rest')
    isLockSaid = state === lock
    lines.push(`Cycle: ${status.cycle.backend ?? '(backend not said)'}, ${state}`)
  } else if (status.cycleError !== undefined) {
    lines.push(`Cycle: history unreadable -- ${status.cycleError}`)
  } else if (lock !== undefined) {
    lines.push(`Cycle: ${lock}`)
    isLockSaid = true
  }
  if (lock !== undefined && !isLockSaid) {
    lines.push(`Cycle lock: ${lock}`)
  }

  return lines
}

function trainText(status: TrainStatus): string {
  const lines = ['apogee train status', ...trainingLines(status)]
  lines.push(
    status.versions.length === 0
      ? 'Versions: none promoted'
      : `Versions: ${status.versions
          .map(version => `${version.backend} ${version.activeVersion === undefined ? '(active version not said)' : `v${version.activeVersion}`}${version.kept !== undefined && version.total !== undefined ? ` (${version.kept} kept of ${version.total})` : ''}`)
          .join(', ')}`,
  )
  if (status.recentRuns.length > 0) {
    lines.push('Recent runs:')
    for (const run of status.recentRuns) {
      lines.push(`  ${[run.id, run.status, run.method ?? '-', run.startedAt ?? '-'].join('  ')}`)
    }
  }

  return lines.join('\n')
}

/** `n` and its noun, plural past one: `1 run`, `3 runs`. */
export function count(n: number, noun: string): string {
  return `${n} ${noun}${n === 1 ? '' : 's'}`
}
