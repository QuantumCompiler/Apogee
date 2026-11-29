// `apogee graph list --output-format json` (the CLI's 58b; machine-mode.md,
// "graph list"): every graph the graph reads take, named graphs first in the
// config's order, then each collection holding a graph of its own. Each row
// carries its kind, whether it is built, its size and its last build (the
// stats read itself, so `graph stats` adds nothing a row lacks), or the error
// its store gave. The rows' `collections` and `sources` (a named graph's
// members, its source trees' paths) are not read: nothing the mod shows
// names them.
import type { ApogeeGraphList, ApogeeGraphRow } from '../../../types'
import { decode } from './document'
import type { Decoded, Reader } from './document'

/** One graph of `graph list` (the contract's). */
export type GraphRow = ApogeeGraphRow

/** `graph list`: every graph, in the document's order. */
export type GraphList = ApogeeGraphList

/** `graph list`'s document, read tolerantly. */
export function decodeGraphList(text: string): Decoded<GraphList> {
  return decode(text, top => ({ graphs: top.list('data', rowOf) }))
}

function rowOf(row: Reader): GraphRow {
  const one: GraphRow = { name: row.text('name'), kind: row.text('kind') }
  const isBuilt = row.flag('built')
  const nodes = row.number('nodes')
  const edges = row.number('edges')
  // null is a graph no build has stamped; absent is lacking.
  const lastBuild = row.nullableText('last_build')
  const error = row.optionalText('error')

  return {
    ...one,
    ...(isBuilt === undefined ? {} : { isBuilt }),
    ...(nodes === undefined ? {} : { nodes }),
    ...(edges === undefined ? {} : { edges }),
    ...(lastBuild === undefined ? {} : { lastBuild }),
    ...(error === undefined ? {} : { error }),
  }
}
