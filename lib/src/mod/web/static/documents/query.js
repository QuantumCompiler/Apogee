// `apogee knowledge query --top-k 5 --rerank off --output-format json --
// <question>` (the mod's 3e; the mod's own /apogee knowledge, plan.ts; design
// 2a's KnowledgeQuery): the records that answer a question, best first, each
// with the score the retriever gave it, and which retriever ran. Read
// tolerantly: a match with no record is passed over.
import { decodeObject } from './reader.js'

/** `{retriever, reranked, matches: [{id, decision, intent, status, score?}]}`. */
export function decodeQuery(document) {
  return decodeObject(document, (top) => ({
    retriever: top.optionalText('retriever') ?? '',
    reranked: top.optionalFlag('reranked') ?? false,
    matches: top
      .list('records', (match) => {
        const record = match.optionalObject('record', (one) => ({
          id: one.text('id'),
          decision: one.text('decision'),
          intent: one.optionalText('intent') ?? '',
          status: one.optionalText('status') ?? '',
        }))
        if (record === undefined) return undefined
        const score = match.optionalNumber('score')
        return score === undefined ? record : { ...record, score }
      })
      .filter((match) => match !== undefined),
  }))
}
