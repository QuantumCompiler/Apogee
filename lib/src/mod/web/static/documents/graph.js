// `apogee graph report --graph <g> --output-format json` and `apogee graph
// stats <g> --output-format json` (the mod's 3e; design 2a's GraphReport and
// GraphStats): what the opened graph's view says beside its page -- the
// report's summary, its busiest entities, its communities and the decisions
// attached; the stats' counts. Read tolerantly: unknown fields ignored, a
// missing one noted.
import { decodeObject, defined, isObject } from './reader.js'

/** `{summary, hubs: [{name, type, degree}], communities: {shown, total}, decisions: {shown, total}}`. */
export function decodeReport(document) {
  return decodeObject(document, (top) => {
    const summary = top.text('human_summary')
    const part = (key, read) => top.optionalObject(key, read) ?? (top.lack(key), undefined)
    const hubs = part('hubs', (hubs) =>
      hubs.list('shown', (hub) => {
        const node = hub.optionalObject('node', (one) => ({ name: one.optionalText('name'), type: one.optionalText('type') ?? '' }))
        const degree = hub.optionalObject('degree', (one) => one.optionalNumber('total'))
        return node?.name === undefined ? undefined : { name: node.name, type: node.type, degree: degree ?? 0 }
      }),
    )
    const communities = part('communities', (part) => ({
      shown: part.list('shown', (row) => defined({ id: row.optionalNumber('id'), size: row.optionalNumber('size') ?? 0, summary: row.optionalText('summary') || undefined })).filter((row) => row.id !== undefined),
      total: part.optionalNumber('total') ?? 0,
    }))
    const decisions = part('decisions', (part) => ({
      shown: part
        .list('shown', (row) => {
          const node = isObject(row.raw('node')) ? row.raw('node') : {}
          const name = typeof node.name === 'string' ? node.name : undefined
          return name === undefined ? undefined : { name, status: typeof node.status === 'string' ? node.status : '', decision: row.optionalText('decision') ?? '' }
        })
        .filter((row) => row !== undefined),
      total: part.optionalNumber('total') ?? 0,
    }))
    return {
      summary,
      hubs: (hubs ?? []).filter((hub) => hub !== undefined),
      communities: communities ?? { shown: [], total: 0 },
      decisions: decisions ?? { shown: [], total: 0 },
    }
  })
}

/** `{nodes, edges, codeFiles?, communities?, staleFiles?}`. */
export function decodeStats(document) {
  return decodeObject(document, (top) =>
    defined({
      nodes: top.number('nodes'),
      edges: top.number('edges'),
      codeFiles: top.optionalNumber('code_files'),
      communities: top.optionalNumber('communities'),
      staleFiles: top.optionalNumber('stale_files'),
    }),
  )
}
