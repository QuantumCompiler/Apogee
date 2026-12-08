// The live loss chart (the mod's 3e), design 2a's LossChart
// (lib/design/prototype/source/presentation/mod/Views/LossChart.tsx): loss
// against iteration, one line per stage, a point for each `iteration` the
// stream sent and nothing between -- no smoothing, no estimate of time left
// -- the stages side by side along the iteration axis, the axes from the
// data's range, and the latest value labelled. Pure: data in, an SVG element
// description out (`{tag, attrs, children, text}`), which draw/svg.js makes
// into elements. Its colours are the stylesheet's (classes only: the CSP
// allows no inline style).

/** The drawing's size in its own units (its viewBox); the page scales it to the column. */
export const LOSS_SIZE = { width: 560, height: 180 }

const PAD = { left: 40, right: 12, top: 12, bottom: 26 }

const round = (value) => Math.round(value * 10) / 10

/** A loss as the chart labels it: 2 decimals. */
export function lossText(loss) {
  return loss.toFixed(2)
}

/**
 * Where each point goes: `{top, floor, perStage, stageCount, stages: [{stage,
 * points: [{iteration, loss, x, y}]}], latest}`. `points` are `{stage,
 * iteration, loss}` in the order the stream sent them; a repeated iteration of
 * a stage is drawn once, as last sent. `iterations` is each stage's count as
 * the stream said it, or undefined; `stages`, how many stages the run has,
 * where known, so the axis is laid out for the whole run from its start.
 */
export function lossGeometry(points, iterations, size = LOSS_SIZE, stages = undefined) {
  const byStage = new Map()
  for (const point of points) {
    if (!byStage.has(point.stage)) byStage.set(point.stage, new Map())
    byStage.get(point.stage).set(point.iteration, point.loss)
  }
  const stageNumbers = [...byStage.keys()].sort((a, b) => a - b)
  const perStage = Math.max(iterations ?? 0, ...points.map((point) => point.iteration), 1)
  const stageCount = Math.max(stageNumbers.at(-1) ?? 1, stages ?? 1, 1)
  const losses = points.map((point) => point.loss)
  const top = losses.length === 0 ? 1 : Math.max(...losses)
  const floor = losses.length === 0 ? 0 : Math.min(0, ...losses)
  const plotWidth = size.width - PAD.left - PAD.right
  const plotHeight = size.height - PAD.top - PAD.bottom
  const x = (stage, iteration) => round(PAD.left + (((stage - 1) * perStage + iteration) / (perStage * stageCount)) * plotWidth)
  const y = (loss) => round(PAD.top + (1 - (loss - floor) / (top - floor || 1)) * plotHeight)
  const series = stageNumbers.map((stage) => ({
    stage,
    points: [...byStage.get(stage).entries()].sort(([a], [b]) => a - b).map(([iteration, loss]) => ({ iteration, loss, x: x(stage, iteration), y: y(loss) })),
  }))
  const newest = points.at(-1)
  const latest = newest === undefined ? undefined : { stage: newest.stage, iteration: newest.iteration, loss: byStage.get(newest.stage).get(newest.iteration), x: x(newest.stage, newest.iteration), y: y(byStage.get(newest.stage).get(newest.iteration)) }
  return { top, floor, perStage, stageCount, stages: series, latest }
}

const node = (tag, attrs, children = [], text = undefined) => (text === undefined ? { tag, attrs, children } : { tag, attrs, children, text })

/** The chart as an SVG element description; `stages` as lossGeometry takes it. */
export function lossChart(points, iterations, size = LOSS_SIZE, stageTotal = undefined) {
  const { width, height } = size
  const geometry = lossGeometry(points, iterations, size, stageTotal)
  const { stages, latest } = geometry
  const count = stages.reduce((sum, stage) => sum + stage.points.length, 0)
  const label =
    latest === undefined
      ? 'Loss against iteration: no point yet'
      : `Loss against iteration: ${count} ${count === 1 ? 'point' : 'points'} over ${stages.length} ${stages.length === 1 ? 'stage' : 'stages'}; the latest, stage ${latest.stage} iteration ${latest.iteration}, loss ${lossText(latest.loss)}`
  const plotWidth = width - PAD.left - PAD.right
  const children = [
    node('line', { class: 'chart-axis', x1: PAD.left, y1: height - PAD.bottom, x2: width - PAD.right, y2: height - PAD.bottom }),
    node('line', { class: 'chart-axis', x1: PAD.left, y1: PAD.top, x2: PAD.left, y2: height - PAD.bottom }),
    node('text', { class: 'chart-label', x: PAD.left - 6, y: PAD.top + 4, 'text-anchor': 'end' }, [], geometry.top.toFixed(1)),
    node('text', { class: 'chart-label', x: PAD.left - 6, y: height - PAD.bottom, 'text-anchor': 'end' }, [], geometry.floor.toFixed(1)),
    node('text', { class: 'chart-label', x: width - PAD.right, y: height - 6, 'text-anchor': 'end' }, [], 'iteration'),
    ...stages.map((stage, index) =>
      node('g', { class: `chart-series series-${index % 2}` }, [
        node('polyline', { class: `chart-line series-${index % 2}`, points: stage.points.map((point) => `${point.x},${point.y}`).join(' ') }),
        ...stage.points.map((point) => node('circle', { class: 'chart-point', cx: point.x, cy: point.y, r: 2.5 })),
        node('text', { class: 'chart-label', x: round(PAD.left + ((stage.stage - 1) / geometry.stageCount) * plotWidth + 4), y: height - 6 }, [], `stage ${stage.stage}`),
      ]),
    ),
  ]
  if (latest !== undefined) {
    // The newest point ringed, and its loss said in the plot's top right corner, clear of every line.
    children.push(node('circle', { class: 'chart-latest-point', cx: latest.x, cy: latest.y, r: 5 }))
    children.push(node('text', { class: 'chart-latest', x: width - PAD.right, y: PAD.top + 4, 'text-anchor': 'end' }, [], `loss ${lossText(latest.loss)}`))
  }
  return node('svg', { class: 'chart loss-chart', viewBox: `0 0 ${width} ${height}`, role: 'img', 'aria-label': label }, children)
}
