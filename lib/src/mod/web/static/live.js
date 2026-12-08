// The live view's state (the mod's 3c): the server's `training` events
// (web/server/training.py) folded into what a running pipeline shows. Pure:
// `nextLive(live, data)` is the view after one event, so node tests it over
// the recorded run.
//
// The events: `following` (a pipeline newly followed: the view starts
// afresh, `source` its stream or a poll and a poll's `why`), `event` (one
// line of its stream, decoded: `stage`, `iteration`, `notice`, `job`,
// `document`, `error`), `polled` (`train pipeline status <id>`'s document)
// and `ended` (its `status`, and whether it was `cancelled`). An event for
// another pipeline, or before any is followed, is passed over.
//
// Since 3e the view keeps the loss chart's points: one per `iteration` with a
// loss, in the order sent, thinned past MAX_POINTS (every other one dropped,
// the newest kept), so a long run's chart keeps its whole shape at a size a
// redraw can carry.

/** The most points the chart keeps; past it, every other one is dropped. */
export const MAX_POINTS = 2000

/** The view after `data`: `{pipeline, source, why, stages: {index: {label, state}}, iteration, points, ended}`, or undefined. */
export function nextLive(live, data) {
  const kind = data?.kind
  if (kind === 'following' && typeof data.pipeline === 'string') {
    return { pipeline: data.pipeline, source: data.source === 'poll' ? 'poll' : 'stream', why: data.why, stages: {}, iteration: undefined, points: [], ended: undefined }
  }
  if (live === undefined || data?.pipeline !== live.pipeline) return live
  if (kind === 'event') return withEvent(live, data.event ?? {})
  if (kind === 'polled') return withPolled(live, data.document)
  if (kind === 'ended') return { ...live, ended: { status: typeof data.status === 'string' ? data.status : undefined, cancelled: data.cancelled === true } }
  return live
}

function withEvent(live, event) {
  if (event.type === 'stage' && typeof event.index === 'number') {
    const known = live.stages[event.index] ?? {}
    const stage = { label: typeof event.label === 'string' ? event.label : (known.label ?? `stage ${event.index}`), state: typeof event.state === 'string' ? event.state : (known.state ?? '') }
    let stages = { ...live.stages, [event.index]: stage }
    // `count` says how many there are: the ones not yet heard from are pending.
    if (typeof event.count === 'number') {
      for (let index = 1; index <= event.count; index += 1) if (stages[index] === undefined) stages = { ...stages, [index]: { label: `stage ${index}`, state: 'pending' } }
    }
    return { ...live, stages }
  }
  if (event.type === 'iteration' && typeof event.iteration === 'number') return { ...live, iteration: event, points: withPoint(live.points ?? [], event) }
  return live
}

/** The chart's points after one `iteration`: a loss is a point (its stage 1 when unsaid); the same iteration again replaces it. */
function withPoint(points, event) {
  if (typeof event.loss !== 'number') return points
  const point = { stage: typeof event.stage === 'number' ? event.stage : 1, iteration: event.iteration, loss: event.loss }
  const last = points.at(-1)
  const next = last !== undefined && last.stage === point.stage && last.iteration === point.iteration ? [...points.slice(0, -1), point] : [...points, point]
  return next.length <= MAX_POINTS ? next : next.filter((_, index) => index % 2 === 0 || index === next.length - 1)
}

/** `train pipeline status`'s stages (`index` from 0, `name`, `status`) as the view's. */
function withPolled(live, document) {
  const stages = document?.pipeline?.stages
  if (!Array.isArray(stages)) return live
  const next = {}
  stages.forEach((stage, position) => {
    const index = typeof stage?.index === 'number' ? stage.index + 1 : position + 1
    next[index] = { label: typeof stage?.name === 'string' ? stage.name : `stage ${index}`, state: typeof stage?.status === 'string' ? stage.status : '' }
  })
  return { ...live, stages: next }
}
