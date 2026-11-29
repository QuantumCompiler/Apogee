// The knowledge records' documents (machine-mode.md): `apogee knowledge list
// --output-format json` (37c's), the records newest first, and `apogee
// knowledge query --output-format json` (the CLI's 58b), the records that best
// answer a question, best first, each with its score, beside the retriever
// that ran and whether a judge reranked them. A record is read for what the
// mod shows: its id, the why, what was chosen, its branch, its discipline, its
// link and when it was captured. Its provenance (who said it) and `raw_ref`
// (the archived conversation's path) are not read.
import type { ApogeeKnowledgeList, ApogeeKnowledgeRecord } from '../../../types'
import { decode } from './document'
import type { Decoded, Reader } from './document'

/** One record (the contract's). */
export type KnowledgeRecord = ApogeeKnowledgeRecord

/** `knowledge list`: the collection and its records. */
export type KnowledgeList = ApogeeKnowledgeList

/** One record a query found, and its score on the retriever's own scale. */
export type ScoredRecord = { record: KnowledgeRecord; score?: number }

/** `knowledge query`: the collection searched, the records best first, the retriever that ran, and what the search noted. */
export type KnowledgeAnswer = {
  db: string
  records: ScoredRecord[]
  /** `lexical`, `vector` or `hybrid`: the one that ran, degraded or not. */
  retriever: string
  isReranked?: boolean
  /** What the search said beside its records (a retriever degraded, a collection left out); none when it said nothing. */
  notes: string[]
}

/** `knowledge list`'s document, read tolerantly. */
export function decodeKnowledgeList(text: string): Decoded<KnowledgeList> {
  return decode(text, top => ({ db: top.text('db'), records: top.list('data', recordOf) }))
}

/** `knowledge query --output-format json`'s document, read tolerantly; a found entry with no record is left out, said. */
export function decodeKnowledgeQuery(text: string): Decoded<KnowledgeAnswer> {
  return decode(text, top => {
    const db = top.text('db')
    const records = top
      .list('records', (found): ScoredRecord | undefined => {
        const record = found.optionalObject('record', recordOf)
        if (record === undefined) {
          found.lack('record')

          return undefined
        }
        const score = found.number('score')

        return score === undefined ? { record } : { record, score }
      })
      .filter(found => found !== undefined)
    const retriever = top.text('retriever')
    const isReranked = top.flag('reranked')
    // Present only where the search said something (knowledge_answer_json).
    const said = top.raw('notes')
    const notes = Array.isArray(said) ? said.filter(note => typeof note === 'string') : []

    return { db, records, retriever, ...(isReranked === undefined ? {} : { isReranked }), notes }
  })
}

function recordOf(record: Reader): KnowledgeRecord {
  const one: KnowledgeRecord = {
    id: record.text('id'),
    intent: record.text('intent'),
    decision: record.text('decision'),
    status: record.text('status'),
    discipline: record.text('discipline'),
    link: record.text('downstream_link'),
    timestamp: record.text('timestamp'),
  }
  const supersedes = record.optionalText('supersedes')

  return supersedes === undefined || supersedes === '' ? one : { ...one, supersedes }
}
