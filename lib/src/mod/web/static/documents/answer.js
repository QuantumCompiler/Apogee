// What one read's answer gives the page, and the reading it leaves.
//
// An answer is what api.js hands on: `{status, body}`, the body 3a's
// /api/read/<name> document (`name, command, exit_code, document, text,
// stderr, ms, at`, and `error` on a 502 or 504), or `{error}` when the
// server could not be reached. `/api/jobs`'s body is its document itself. Its outcome, as the mod's client reads it
// (src/business/client/client.ts) and design 2a words it:
//
// - a document, read whatever the exit status (the mod's rule);
// - an older binary: exit 106 or 109 and no document, the binary's own
//   parser refusing the read's words;
// - an empty store: `knowledge list` before the CLI's 65a exits 1 saying
//   "no knowledge collection named …" (the ticket's W9), which is no records
//   yet, not a failure; `knowledge query` still says it on a fresh store (3e);
// - a failure, in the CLI's words: stderr's last line and how it exited.
import { decodeReport, decodeStats } from './graph.js'
import { decodeGraphs } from './graphs.js'
import { decodeJobs } from './jobs.js'
import { decodeKnowledge } from './knowledge.js'
import { decodeLedger } from './ledger.js'
import { decodeModels } from './models.js'
import { decodeQuery } from './query.js'
import { decodeRoles } from './roles.js'
import { decodeTraining } from './training.js'
import { decodeVersion } from './version.js'

/** Each read's decoder, by the server's row name; `jobs` is the server's own list. */
const DECODERS = {
  roles: decodeRoles,
  models: decodeModels,
  training: decodeTraining,
  ledger: decodeLedger,
  graphs: decodeGraphs,
  knowledge: decodeKnowledge,
  jobs: decodeJobs,
  // The richer views' rows (3e): a graph opened, a question asked.
  'graph-report': decodeReport,
  'graph-stats': decodeStats,
  'knowledge-query': decodeQuery,
}

/** The reads a fresh store answers with NO_COLLECTION's sentence, which is no records yet. */
const KNOWLEDGE_READS = ['knowledge', 'knowledge-query']

/** The exits with which the binary's parser refuses words it lacks (the mod's REFUSED_WORDS_EXIT_CODES). */
export const REFUSED_WORDS_EXIT_CODES = [106, 109]

/** The sentence `knowledge list` exits 1 with on a fresh store before 65a (knowledge.cpp:216). */
const NO_COLLECTION = /no knowledge collection named/

/** The last line of `text` with something on it. */
function lastLine(text) {
  return (typeof text === 'string' ? text : '')
    .split(/\r?\n/)
    .map((line) => line.trim())
    .filter((line) => line !== '')
    .pop()
}

/** How the child ended, as the Mac app and design 2a say it (Python's returncode is minus the signal). */
function exitWords(code) {
  return code < 0 ? `ended by signal ${-code}` : `exited with status ${code}`
}

/** `{kind: 'document', value, missing} | {kind: 'older'} | {kind: 'empty'} | {kind: 'failed', words}`. */
export function outcomeOf(name, answer) {
  if (answer.error !== undefined) return { kind: 'failed', words: `the page could not reach its server: ${answer.error}` }
  const body = answer.body ?? {}
  if (answer.status !== 200) {
    const said = lastLine(body.stderr)
    const error = body.error ?? `the server answered ${answer.status}`
    return { kind: 'failed', words: said === undefined || answer.status !== 504 ? error : `${said} -- ${error}` }
  }
  if (name === 'jobs') return decoded(DECODERS.jobs(body))
  const code = body.exit_code
  if (name === 'version') {
    const line = decodeVersion(body.text)
    if (line !== undefined) return { kind: 'document', value: line, missing: [] }
    if (code !== 0 && typeof code === 'number') return failed(body)
    return { kind: 'failed', words: 'apogee version printed a line this page does not read' }
  }
  const document = body.document
  if (document === null || document === undefined) {
    if (REFUSED_WORDS_EXIT_CODES.includes(code)) return { kind: 'older' }
    if (KNOWLEDGE_READS.includes(name) && code === 1 && NO_COLLECTION.test(body.stderr ?? '')) return { kind: 'empty' }
    if (code !== 0 && typeof code === 'number') return failed(body)
    return { kind: 'failed', words: 'apogee printed something that is not one JSON document' }
  }
  return decoded(DECODERS[name](document))
}

function decoded(read) {
  if (read.kind === 'unreadable') return { kind: 'failed', words: 'apogee printed a document this page does not read' }
  return { kind: 'document', value: read.value, missing: read.missing }
}

function failed(body) {
  return { kind: 'failed', words: `${lastLine(body.stderr) ?? 'apogee said nothing'} (${exitWords(body.exit_code)})` }
}

/**
 * The reading an outcome leaves, after `previous`: a document replaces
 * everything, stamped `at`; a failure keeps the last good document beside
 * its words; an older binary or an empty store stands alone.
 */
export function nextRead(previous, outcome, at) {
  switch (outcome.kind) {
    case 'document':
      return { good: { value: outcome.value, missing: outcome.missing, at } }
    case 'older':
      return { older: true }
    case 'empty':
      return { empty: true, at }
    default:
      return previous.good === undefined ? { failure: outcome.words } : { good: previous.good, failure: outcome.words }
  }
}
