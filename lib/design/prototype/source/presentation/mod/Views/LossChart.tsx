import type { LossPoint } from '../ViewModels/WebPageViewModel'

/** Each stage's line: the accent for the first, the secondary text for the next, alternating. */
const strokes = ['var(--status-accent)', 'var(--text-secondary)'] as const

/**
 * The live loss chart (design 2a; mod 3e builds it in SVG): loss against
 * iteration, one line per stage, a point for each `iteration` the stream
 * sent and nothing between -- no smoothing, no estimate of time left. The
 * page's own SVG, no library.
 */
export function LossChart({ points, iterations, width = 560, height = 180 }: { readonly points: readonly LossPoint[]; readonly iterations: number | undefined; readonly width?: number; readonly height?: number }) {
  const pad = { left: 40, right: 12, top: 12, bottom: 26 }
  const stages = [...new Set(points.map((point) => point.stage))].sort((a, b) => a - b)
  const perStage = Math.max(iterations ?? 0, ...points.map((point) => point.iteration), 1)
  const stageCount = Math.max(stages.at(-1) ?? 1, 1)
  const across = perStage * stageCount
  const losses = points.map((point) => point.loss)
  const top = losses.length === 0 ? 1 : Math.max(...losses)
  const floor = losses.length === 0 ? 0 : Math.min(0, Math.min(...losses))
  const x = (point: LossPoint) => pad.left + (((point.stage - 1) * perStage + point.iteration) / across) * (width - pad.left - pad.right)
  const y = (loss: number) => pad.top + (1 - (loss - floor) / (top - floor || 1)) * (height - pad.top - pad.bottom)
  return (
    <svg role="img" aria-label={`Loss against iteration: ${points.length} ${points.length === 1 ? 'point' : 'points'}`} viewBox={`0 0 ${width} ${height}`} width="100%" style={{ display: 'block', maxWidth: width }}>
      <line x1={pad.left} y1={height - pad.bottom} x2={width - pad.right} y2={height - pad.bottom} stroke="var(--line-border)" />
      <line x1={pad.left} y1={pad.top} x2={pad.left} y2={height - pad.bottom} stroke="var(--line-border)" />
      <text x={pad.left - 6} y={pad.top + 4} textAnchor="end" fill="var(--text-tertiary)" style={{ fontSize: 'var(--t-meta)' }}>
        {top.toFixed(1)}
      </text>
      <text x={pad.left - 6} y={height - pad.bottom} textAnchor="end" fill="var(--text-tertiary)" style={{ fontSize: 'var(--t-meta)' }}>
        {floor.toFixed(1)}
      </text>
      <text x={width - pad.right} y={height - 6} textAnchor="end" fill="var(--text-tertiary)" style={{ fontSize: 'var(--t-meta)' }}>
        iteration
      </text>
      {stages.map((stage, index) => {
        const mine = points.filter((point) => point.stage === stage)
        const stroke = strokes[index % strokes.length]
        return (
          <g key={stage}>
            <polyline fill="none" stroke={stroke} strokeWidth={2} points={mine.map((point) => `${x(point).toFixed(1)},${y(point.loss).toFixed(1)}`).join(' ')} />
            {mine.map((point) => (
              <circle key={point.iteration} cx={x(point)} cy={y(point.loss)} r={2.5} fill={stroke} />
            ))}
            <text x={pad.left + ((stage - 1) / stageCount) * (width - pad.left - pad.right) + 4} y={height - 6} fill="var(--text-tertiary)" style={{ fontSize: 'var(--t-meta)' }}>
              stage {stage}
            </text>
          </g>
        )
      })}
    </svg>
  )
}
