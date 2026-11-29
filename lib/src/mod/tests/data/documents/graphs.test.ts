// `graph list` read tolerantly (the CLI's 58b): every graph in the
// document's order, each with its kind and size, a store that could not be
// read said by its row's error; nothing listed is none, and a missing field
// is said.
import { expect, test } from 'claude-code/testing'

import { decodeGraphList } from '../../../src/data/documents/graphs'
import { GRAPH_LIST, GRAPH_LIST_EMPTY, GRAPH_LIST_UNREADABLE } from '../../support/recorded'

test('the recorded graphs read in their order, each with its kind, whether it is built, its size and its last build', () => {
  const decoded = decodeGraphList(GRAPH_LIST)

  expect(decoded).toEqual({
    kind: 'read',
    value: {
      graphs: [
        { name: 'shop', kind: 'named', isBuilt: true, nodes: 6, edges: 6, lastBuild: '2026-11-29T01:02:10Z' },
        { name: 'idle', kind: 'named', isBuilt: false, nodes: 0, edges: 0 },
        { name: 'notes', kind: 'collection', isBuilt: true, nodes: 2, edges: 1, lastBuild: '2026-11-29T01:02:10Z' },
      ],
    },
    missing: [],
  })
})

test("a graph whose store could not be read keeps its row's error", () => {
  const decoded = decodeGraphList(GRAPH_LIST_UNREADABLE)

  expect(decoded.kind === 'read' && decoded.value.graphs.map(graph => [graph.name, graph.error])).toEqual([
    ['shop', undefined],
    ['idle', undefined],
    ['broken', 'database error: file is not a database'],
    ['notes', undefined],
  ])
  expect(decoded.kind === 'read' && decoded.missing).toEqual([])
})

test('a document listing nothing is no graph, nothing lacking', () => {
  expect(decodeGraphList(GRAPH_LIST_EMPTY)).toEqual({ kind: 'read', value: { graphs: [] }, missing: [] })
})

test('a field a row lacks is said under its path; a last build of null is none, unsaid', () => {
  const decoded = decodeGraphList('{"data":[{"name":"shop","kind":"named","built":true,"last_build":null},{"name":"x"}],"object":"list"}')

  expect(decoded).toEqual({
    kind: 'read',
    value: { graphs: [{ name: 'shop', kind: 'named', isBuilt: true }, { name: 'x', kind: '' }] },
    missing: ['data[0].nodes', 'data[0].edges', 'data[1].kind', 'data[1].built', 'data[1].nodes', 'data[1].edges', 'data[1].last_build'],
  })
})

test('text that is no document is unreadable, with what it began with', () => {
  expect(decodeGraphList('A subcommand is required\n')).toEqual({ kind: 'unreadable', reason: 'not a JSON document: "A subcommand is required"' })
})
