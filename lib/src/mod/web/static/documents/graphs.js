// `apogee graph list --output-format json` (the CLI's 58b; the mod's
// graphs.ts, design 2a's GraphListEntry): every graph the graph reads take,
// its kind, whether it is built, its size, its last build (null: never
// built), its sources, or the error its store gave.
import { decodeObject, defined } from './reader.js'

/** `{graphs: [{name, kind, built, nodes, edges, lastBuild?, sources, error?}]}`, read tolerantly. */
export function decodeGraphs(document) {
  return decodeObject(document, (top) => ({
    graphs: top
      .list('data', (row) =>
        defined({
          name: row.text('name'),
          kind: row.text('kind'),
          built: row.flag('built'),
          nodes: row.number('nodes'),
          edges: row.number('edges'),
          lastBuild: row.nullableText('last_build') || undefined,
          sources: row.optionalTexts('sources'),
          error: row.optionalText('error'),
        }),
      )
      .filter((row) => row.name !== ''),
  }))
}
