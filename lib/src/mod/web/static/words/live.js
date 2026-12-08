// The live view's words (the mod's 3c), design 2a's LiveFace
// (lib/design/prototype/source/presentation/mod/ViewModels/WebPageViewModel.ts):
// the pipeline, where its news comes from, each stage and its state, the
// newest iteration's numbers, and a note -- waiting for an iteration, why it
// is polled, or how it ended by what its exit means. Pure, over live.js's state.
// Since 3e the loss chart's points (charts/loss.js draws them) from a stream;
// polled, there is none, and the note says why.

export const LIVE_WORDS = {
  stream: 'from its stream',
  poll: 'from train status, every 5 s',
  waiting: 'Following the pipeline: no iteration yet.',
  older:
    'Live progress of a run another process started arrives with apogee 0.2.4 (train pipeline attach). Until then, its stages as train status says them, read every 5 s while this tab is open; no chart.',
  unlogged: 'This run began before Apogee kept its events: its stages as train pipeline status says them, read every 5 s while this tab is open; no chart.',
  ended: (how) => `The pipeline ${how}: training and the ledger read again.`,
}

/** How a run ended, by what its exit means: complete, aborted or failed, cancelled. */
function endedWords(ended) {
  if (ended.cancelled) return 'was cancelled'
  if (ended.status === 'complete') return 'completed'
  if (ended.status === 'aborted' || ended.status === 'failed') return ended.status
  return 'ended'
}

/** A number as the CLI's status line says it: at most 2 decimals for the loss. */
function lossWords(loss) {
  return Number.isInteger(loss) ? String(loss) : loss.toFixed(2)
}

function iterationWords(it) {
  const parts = [`stage ${it.stage ?? 1}`, `iteration ${it.iteration}${typeof it.iterations === 'number' ? ` of ${it.iterations}` : ''}`]
  if (typeof it.loss === 'number') parts.push(`loss ${lossWords(it.loss)}`)
  if (typeof it.lr === 'number') parts.push(`lr ${it.lr}`)
  if (typeof it.throughput === 'number') parts.push(`${it.throughput} it/s`)
  return parts.join(' · ')
}

/** `{pipeline, source, stages: [{label, state}], latest, chart, note, ended}`, or undefined when nothing is followed; `chart` (`{points, iterations, stages}`) only from a stream. */
export function liveFace(live) {
  if (live === undefined) return undefined
  const stages = Object.keys(live.stages)
    .map(Number)
    .sort((a, b) => a - b)
    .map((index) => live.stages[index])
  const latest = live.source === 'stream' && live.iteration !== undefined ? iterationWords(live.iteration) : undefined
  let note
  if (live.ended !== undefined) note = LIVE_WORDS.ended(endedWords(live.ended))
  else if (live.source === 'poll') note = live.why === 'unlogged' ? LIVE_WORDS.unlogged : LIVE_WORDS.older
  else if (latest === undefined) note = LIVE_WORDS.waiting
  const chart = live.source === 'stream' ? { points: live.points ?? [], iterations: typeof live.iteration?.iterations === 'number' ? live.iteration.iterations : undefined, stages: stages.length === 0 ? undefined : stages.length } : undefined
  return { pipeline: live.pipeline, source: LIVE_WORDS[live.source], stages, latest, chart, note, ended: live.ended !== undefined }
}
