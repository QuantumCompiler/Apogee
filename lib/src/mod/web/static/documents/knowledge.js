// `apogee knowledge list --output-format json` (37c's; the mod's
// knowledge.ts, design 2a's KnowledgeRecord): the collection and its
// records, newest first, each read for what the page shows.
import { decodeObject } from './reader.js'

/** `{db, records: [{id, decision, intent, status, timestamp}]}`, read tolerantly. */
export function decodeKnowledge(document) {
  return decodeObject(document, (top) => ({
    db: top.text('db'),
    records: top.list('data', (record) => ({
      id: record.text('id'),
      decision: record.text('decision'),
      intent: record.text('intent'),
      status: record.text('status'),
      timestamp: record.text('timestamp'),
    })),
  }))
}
