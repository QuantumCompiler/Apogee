// `knowledge list` and `knowledge query` read tolerantly: the records in the
// document's order (newest first, as the CLI lists them; best first, as it
// ranks them), each with the why, what was chosen, its branch and when it was
// captured; a query's retriever, whether it was reranked and its notes. A
// missing field is said.
import { expect, test } from 'claude-code/testing'

import { decodeKnowledgeList, decodeKnowledgeQuery } from '../../../src/data/documents/knowledge'
import { KNOWLEDGE_LIST, KNOWLEDGE_QUERY, KNOWLEDGE_QUERY_NONE } from '../../support/recorded'

test('the recorded records read newest first, as the CLI lists them, each with its branch and capture time', () => {
  const decoded = decodeKnowledgeList(KNOWLEDGE_LIST)

  expect(decoded.kind).toBe('read')
  if (decoded.kind !== 'read') return
  expect(decoded.missing).toEqual([])
  expect(decoded.value.db).toBe('knowledge')
  expect(decoded.value.records.map(record => [record.id, record.status, record.discipline])).toEqual([
    ['kr-20261129T010216Z-5e2e91', 'shipped', 'ux'],
    ['kr-20261129T010215Z-a6d9ef', 'shipped', 'ux'],
    ['kr-20261129T010214Z-bf5644', 'shipped', 'product'],
    ['kr-20261129T010213Z-b9ae78', 'shipped', 'eng'],
    ['kr-20261129T010211Z-87fb0a', 'rejected', 'ux'],
    ['kr-20261129T010210Z-6ae726', 'shipped', 'eng'],
  ])
  expect(decoded.value.records[1]).toEqual({
    id: 'kr-20261129T010215Z-a6d9ef',
    intent: 'A cancel button beside back confused testers, so checkout keeps back alone.',
    decision: 'Remove the cancel button.',
    status: 'shipped',
    discipline: 'ux',
    link: 'APO-31',
    timestamp: '2026-11-29T01:02:15.393720Z',
  })
})

test('a query reads its records best first, each with its score, and the retriever that ran', () => {
  const decoded = decodeKnowledgeQuery(KNOWLEDGE_QUERY)

  expect(decoded.kind).toBe('read')
  if (decoded.kind !== 'read') return
  expect(decoded.missing).toEqual([])
  expect({ ...decoded.value, records: decoded.value.records.map(one => [one.record.id, one.score]) }).toEqual({
    db: 'knowledge',
    records: [
      ['kr-20261129T010215Z-a6d9ef', 0.6203136286223162],
      ['kr-20261129T010216Z-5e2e91', 0.61654691204597],
    ],
    retriever: 'lexical',
    isReranked: false,
    notes: [],
  })
  expect(decoded.value.records[1]?.record.intent).toBe('We dropped the cancel button because testers kept mistaking it for back.')
})

test('a query no record answers is no record, nothing lacking', () => {
  expect(decodeKnowledgeQuery(KNOWLEDGE_QUERY_NONE)).toEqual({
    kind: 'read',
    value: { db: 'knowledge', records: [], retriever: 'lexical', isReranked: false, notes: [] },
    missing: [],
  })
})

test("a query's notes are read where it has them, and a record it lacks is said", () => {
  const decoded = decodeKnowledgeQuery(
    '{"db":"knowledge","object":"knowledge.query","records":[{"score":0.5}],"reranked":false,"retriever":"lexical","notes":["vector search needs an embedder: searched lexically"]}',
  )

  expect(decoded).toEqual({
    kind: 'read',
    value: { db: 'knowledge', records: [], retriever: 'lexical', isReranked: false, notes: ['vector search needs an embedder: searched lexically'] },
    missing: ['records[0].record'],
  })
})

test('a field a record lacks is said under its path; one it has but need not is kept only where set', () => {
  const decoded = decodeKnowledgeList('{"db":"knowledge","object":"list","data":[{"id":"kr-1","intent":"why","status":"superseded","supersedes":"kr-0"}]}')

  expect(decoded).toEqual({
    kind: 'read',
    value: { db: 'knowledge', records: [{ id: 'kr-1', intent: 'why', decision: '', status: 'superseded', discipline: '', link: '', timestamp: '', supersedes: 'kr-0' }] },
    missing: ['data[0].decision', 'data[0].discipline', 'data[0].downstream_link', 'data[0].timestamp'],
  })
})

test('text that is no document is unreadable', () => {
  expect(decodeKnowledgeList('').kind).toBe('unreadable')
  expect(decodeKnowledgeQuery('No matching records in "knowledge" [lexical].\n')).toEqual({
    kind: 'unreadable',
    reason: 'not a JSON document: "No matching records in "knowledge" [lexical]."',
  })
})
