// A backend's version ledger as a timeline (the mod's 3e), design 2a's
// LedgerTimeline (lib/design/prototype/source/presentation/mod/Views/LedgerTimeline.tsx):
// each version along one line in the order it was promoted (`promoted_at`),
// evenly spaced so their words never overlap, each with when it was
// promoted, its run and its eval; the active one marked, the pruned dimmed.
// A version whose `promoted_at` is missing or no date is listed apart, never
// placed. Pure: data in, an SVG element description out (draw/svg.js draws
// it); the look is the stylesheet's.

/** The least room each version has, so its run and date never meet the next one's. */
const STEP = 150
const MIN_WIDTH = 640
const HEIGHT = 100
/** Room at each end for the first and last version's words, centred on their dot. */
const EDGE = 80

/** When `iso` was, in milliseconds, or undefined when it is no date. */
function timeOf(iso) {
  if (typeof iso !== 'string' || !/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}/.test(iso)) return undefined
  const at = Date.parse(iso)
  return Number.isNaN(at) ? undefined : at
}

/**
 * `{placed, undated}`: the versions with a date, in the order promoted (the
 * same instant by version number), and those without one, in the ledger's
 * order. Each version is the section's: `{number, promotedAt, …}`.
 */
export function placeVersions(versions) {
  const placed = []
  const undated = []
  for (const version of versions) (timeOf(version.promotedAt) === undefined ? undated : placed).push(version)
  placed.sort((a, b) => timeOf(a.promotedAt) - timeOf(b.promotedAt) || (a.number ?? 0) - (b.number ?? 0))
  return { placed, undated }
}

const node = (tag, attrs, children = [], text = undefined) => (text === undefined ? { tag, attrs, children } : { tag, attrs, children, text })

/**
 * The timeline of `backend`'s placed versions as an SVG element description.
 * Each version is `{version: 'v2', promoted, run, eval, active, pruned}`.
 */
export function timelineChart(backend, placed) {
  const count = Math.max(placed.length, 1)
  const width = Math.max(MIN_WIDTH, EDGE * 2 + (count - 1) * STEP)
  const step = (width - EDGE * 2) / Math.max(count - 1, 1)
  const x = (index) => (count === 1 ? width / 2 : EDGE + index * step)
  const label = `${backend}’s versions in the order promoted: ${placed.map((one) => `${one.version}${one.active ? ' active' : ''}${one.pruned ? ' pruned' : ''}`).join(', ')}`
  return node('svg', { class: 'chart timeline', viewBox: `0 0 ${width} ${HEIGHT}`, width, height: HEIGHT, role: 'img', 'aria-label': label }, [
    node('line', { class: 'timeline-line', x1: x(0), y1: 30, x2: x(count - 1), y2: 30 }),
    ...placed.map((one, index) =>
      node('g', { class: ['timeline-version', one.pruned ? 'pruned' : '', one.active ? 'active' : ''].filter(Boolean).join(' ') }, [
        node('title', {}, [], `${one.version}${one.active ? ', active' : ''}: run ${one.run}, promoted ${one.promoted}, ${one.pruned ? 'pruned' : `eval ${one.eval}`}`),
        node('circle', { class: 'timeline-dot', cx: x(index), cy: 30, r: one.active ? 9 : 6 }),
        node('text', { class: 'timeline-name', x: x(index), y: 12, 'text-anchor': 'middle' }, [], one.active ? `${one.version} · active` : one.version),
        node('text', { class: 'timeline-when', x: x(index), y: 56, 'text-anchor': 'middle' }, [], one.promoted),
        node('text', { class: 'timeline-run', x: x(index), y: 72, 'text-anchor': 'middle' }, [], one.run),
        node('text', { class: 'timeline-eval', x: x(index), y: 88, 'text-anchor': 'middle' }, [], one.pruned ? 'pruned' : `eval ${one.eval}`),
      ]),
    ),
  ])
}
