// `apogee train versions --output-format json` (the mod's versions.ts;
// design 2a's VersionLedger): every backend's version ledger, each version
// with its run, when it was promoted, its gate and whether retention pruned
// it. A version naming none of its three weights fields is said, as the mod
// says it.
import { decodeObject, defined } from './reader.js'

const WEIGHTS = ['gguf_path', 'mlx_path', 'adapter_path']

/** `{ledgers: [{backend, active, versions: [{version, run, promotedAt, evalScore?, evalPassed?, pruned}]}]}`, read tolerantly. */
export function decodeLedger(document) {
  return decodeObject(document, (top) => ({
    ledgers: top.list('data', (ledger) => ({
      backend: ledger.text('backend_name'),
      active: ledger.nullableNumber('active_version'),
      versions: ledger.list('versions', (entry) => {
        if (!WEIGHTS.some((key) => typeof entry.raw(key) === 'string')) entry.lack(WEIGHTS.join('|'))
        return defined({
          version: entry.number('version'),
          run: entry.text('run_id'),
          promotedAt: entry.text('promoted_at'),
          evalScore: entry.optionalNumber('eval_score'),
          evalPassed: entry.optionalFlag('eval_passed'),
          pruned: entry.has('pruned_at') && entry.raw('pruned_at') !== null,
        })
      }),
    })),
  }))
}
