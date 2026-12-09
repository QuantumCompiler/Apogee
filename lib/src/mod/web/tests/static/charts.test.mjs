// The page's SVG drawings (web/static/charts/, the mod's 3e): pure functions
// from data to an SVG element description, drawn by hand with no library.
// The loss chart: loss against iteration, one line per stage, axes from the
// data's range, the latest value labelled; an empty and a one-point series.
// The ledger timeline: versions in the order of `promoted_at`, the active one
// marked, the pruned dimmed, a version with no date listed and not placed.
import assert from 'node:assert/strict'
import { test } from 'node:test'

import { LOSS_SIZE, lossChart, lossGeometry } from '../../static/charts/loss.js'
import { placeVersions, timelineChart } from '../../static/charts/timeline.js'

/** Every node of a description, depth first. */
function nodes(description) {
  return [description, ...(description.children ?? []).flatMap(nodes)]
}

const texts = (description) => nodes(description).filter((node) => node.tag === 'text').map((node) => node.text)

const twoStages = [
  { stage: 1, iteration: 1, loss: 2.0 },
  { stage: 1, iteration: 2, loss: 1.5 },
  { stage: 2, iteration: 1, loss: 1.0 },
  { stage: 2, iteration: 2, loss: 0.5 },
]

test('loss: one series per stage, across the stages in turn, axes from the data’s range', () => {
  const geometry = lossGeometry(twoStages, 2)
  assert.equal(geometry.top, 2.0)
  assert.equal(geometry.floor, 0)
  assert.deepEqual(
    geometry.stages.map((stage) => stage.stage),
    [1, 2],
  )
  const { width, height } = LOSS_SIZE
  // Stage 1's last iteration is halfway along; stage 2's last at the right edge.
  assert.equal(geometry.stages[0].points[1].x, 40 + 0.5 * (width - 40 - 12))
  assert.equal(geometry.stages[1].points[1].x, width - 12)
  // The highest loss at the top of the plot, a loss of 0 on its floor.
  assert.equal(geometry.stages[0].points[0].y, 12)
  assert.equal(geometry.stages[1].points[1].y, Math.round((12 + 0.75 * (height - 12 - 26)) * 10) / 10)
  assert.deepEqual(geometry.latest, { stage: 2, iteration: 2, loss: 0.5, x: width - 12, y: geometry.stages[1].points[1].y })
})

test('loss: a negative loss lowers the floor; iterations unsaid come from the points', () => {
  const geometry = lossGeometry([{ stage: 1, iteration: 4, loss: -1 }, { stage: 1, iteration: 8, loss: 3 }], undefined)
  assert.equal(geometry.floor, -1)
  assert.equal(geometry.top, 3)
  assert.equal(geometry.perStage, 8)
  assert.equal(geometry.stages[0].points[1].x, LOSS_SIZE.width - 12)
})

test('loss: the run’s stage count, where known, lays the axis out for every stage from the first point', () => {
  const geometry = lossGeometry([{ stage: 1, iteration: 20, loss: 1 }], 20, LOSS_SIZE, 2)
  assert.equal(geometry.stageCount, 2)
  assert.equal(geometry.stages[0].points[0].x, 40 + 0.5 * (LOSS_SIZE.width - 40 - 12))
})

test('loss: a repeated iteration is drawn once, as it was last sent, and points are drawn in iteration order', () => {
  const geometry = lossGeometry(
    [
      { stage: 1, iteration: 2, loss: 1.0 },
      { stage: 1, iteration: 1, loss: 2.0 },
      { stage: 1, iteration: 2, loss: 0.9 },
    ],
    2,
  )
  assert.deepEqual(
    geometry.stages[0].points.map((point) => [point.iteration, point.loss]),
    [
      [1, 2.0],
      [2, 0.9],
    ],
  )
})

test('loss: the chart’s description -- axes, a polyline and a point per iteration per stage, each stage named, the latest labelled', () => {
  const chart = lossChart(twoStages, 2)
  assert.equal(chart.tag, 'svg')
  assert.equal(chart.attrs.viewBox, `0 0 ${LOSS_SIZE.width} ${LOSS_SIZE.height}`)
  assert.equal(chart.attrs.role, 'img')
  assert.equal(chart.attrs['aria-label'], 'Loss against iteration: 4 points over 2 stages; the latest, stage 2 iteration 2, loss 0.50')
  const all = nodes(chart)
  assert.equal(all.filter((node) => node.tag === 'polyline').length, 2)
  assert.equal(all.filter((node) => node.tag === 'circle' && node.attrs.class === 'chart-point').length, 4)
  assert.deepEqual(
    all.filter((node) => node.tag === 'polyline').map((node) => node.attrs.class),
    ['chart-line series-0', 'chart-line series-1'],
  )
  assert.deepEqual(texts(chart), ['2.0', '0.0', 'iteration', 'stage 1', 'stage 2', 'loss 0.50'])
  const latest = all.find((node) => node.attrs?.class === 'chart-latest')
  assert.equal(latest.attrs['text-anchor'], 'end')
  const ring = all.find((node) => node.attrs?.class === 'chart-latest-point')
  assert.deepEqual([ring.attrs.cx, ring.attrs.cy], [lossGeometry(twoStages, 2).latest.x, lossGeometry(twoStages, 2).latest.y])
  // No colour or style in the description: the stylesheet draws it (the CSP allows no inline style).
  assert.ok(all.every((node) => node.attrs?.style === undefined && node.attrs?.fill === undefined && node.attrs?.stroke === undefined))
})

test('loss: an empty series draws the axes alone; one point draws its point, labelled', () => {
  const empty = lossChart([], 20)
  assert.equal(empty.attrs['aria-label'], 'Loss against iteration: no point yet')
  assert.deepEqual(texts(empty), ['1.0', '0.0', 'iteration'])
  assert.equal(
    nodes(empty).filter((node) => node.tag === 'line').length,
    2,
  )
  const one = lossChart([{ stage: 1, iteration: 1, loss: 1.234 }], 20)
  assert.equal(one.attrs['aria-label'], 'Loss against iteration: 1 point over 1 stage; the latest, stage 1 iteration 1, loss 1.23')
  assert.equal(nodes(one).filter((node) => node.attrs?.class === 'chart-point').length, 1)
  assert.deepEqual(texts(one), ['1.2', '0.0', 'iteration', 'stage 1', 'loss 1.23'])
  assert.equal(nodes(one).filter((node) => node.attrs?.class === 'chart-latest-point').length, 1)
})

const version = (number, promotedAt, extra = {}) => ({ number, version: `v${number}`, run: `run-${number}`, promotedAt, promoted: promotedAt, eval: '100%', active: false, pruned: false, ...extra })

test('timeline: versions placed in the order of promoted_at, a version with no date listed and not placed', () => {
  const versions = [version(3, '2026-12-08T07:00:00Z'), version(1, '2026-12-08T05:00:00Z'), version(4, ''), version(2, '2026-12-08T06:00:00Z'), version(5, 'yesterday')]
  const { placed, undated } = placeVersions(versions)
  assert.deepEqual(
    placed.map((one) => one.number),
    [1, 2, 3],
  )
  assert.deepEqual(
    undated.map((one) => one.number),
    [4, 5],
  )
  // The same instant: by version.
  assert.deepEqual(
    placeVersions([version(2, '2026-12-08T05:00:00Z'), version(1, '2026-12-08T05:00:00Z')]).placed.map((one) => one.number),
    [1, 2],
  )
})

test('timeline: each placed version on the line with its date, run and eval; the active one marked, the pruned dimmed', () => {
  const placed = [version(1, '2026-12-08T05:00:00Z', { pruned: true, eval: '100%' }), version(2, '2026-12-08T06:00:00Z', { promoted: '2026-12-08 06:00' }), version(3, '2026-12-08T07:00:00Z', { active: true, eval: '50%, failed' })]
  const chart = timelineChart('tuned', placed)
  assert.equal(chart.tag, 'svg')
  assert.equal(chart.attrs['aria-label'], 'tuned’s versions in the order promoted: v1 pruned, v2, v3 active')
  const groups = nodes(chart).filter((node) => node.tag === 'g')
  assert.deepEqual(
    groups.map((group) => group.attrs.class),
    ['timeline-version pruned', 'timeline-version', 'timeline-version active'],
  )
  assert.deepEqual(texts(groups[1]), ['v2', '2026-12-08 06:00', 'run-2', 'eval 100%'])
  assert.deepEqual(texts(groups[2]), ['v3 · active', '2026-12-08T07:00:00Z', 'run-3', 'eval 50%, failed'])
  assert.deepEqual(texts(groups[0]).at(-1), 'pruned')
  const circles = groups.map((group) => group.children.find((node) => node.tag === 'circle'))
  assert.ok(circles[2].attrs.r > circles[1].attrs.r)
  // Left to right, evenly spaced.
  const xs = circles.map((circle) => circle.attrs.cx)
  assert.ok(xs[0] < xs[1] && xs[1] < xs[2])
  assert.equal(xs[1] - xs[0], xs[2] - xs[1])
})

test('timeline: one version sits in the middle; many widen the drawing so their words never overlap', () => {
  const one = timelineChart('tuned', [version(1, '2026-12-08T05:00:00Z', { active: true })])
  const circle = nodes(one).find((node) => node.tag === 'circle')
  assert.equal(circle.attrs.cx, Number(one.attrs.width) / 2)
  const many = timelineChart(
    'tuned',
    Array.from({ length: 9 }, (_, index) => version(index + 1, `2026-12-08T0${index}:00:00Z`)),
  )
  const xs = nodes(many)
    .filter((node) => node.tag === 'circle')
    .map((node) => node.attrs.cx)
  assert.ok(xs[1] - xs[0] >= 140)
  assert.equal(many.attrs.viewBox, `0 0 ${many.attrs.width} ${many.attrs.height}`)
})
