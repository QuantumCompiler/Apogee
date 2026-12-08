import type { WebPageFace } from '../ViewModels/WebPageViewModel'

type Ledger = WebPageFace['ledger']['ledgers'][number]

/**
 * A backend's version ledger as a timeline (design 2a; mod 3e builds it in
 * SVG): each version in order, promoted when and its eval, the active one
 * marked, the pruned ones dimmed -- what `train versions` lists, nothing
 * more.
 */
export function LedgerTimeline({ ledger, width = 640 }: { readonly ledger: Ledger; readonly width?: number }) {
  const count = Math.max(ledger.versions.length, 1)
  const height = 92
  const step = (width - 80) / Math.max(count - 1, 1)
  const x = (index: number) => (count === 1 ? width / 2 : 40 + index * step)
  return (
    <svg role="img" aria-label={`${ledger.backend}'s versions: ${ledger.versions.map((version) => `v${version.version}${version.active ? ' active' : ''}${version.pruned ? ' pruned' : ''}`).join(', ')}`} viewBox={`0 0 ${width} ${height}`} width="100%" style={{ display: 'block', maxWidth: width }}>
      <line x1={x(0)} y1={30} x2={x(count - 1)} y2={30} stroke="var(--line-border)" strokeWidth={2} />
      {ledger.versions.map((version, index) => (
        <g key={version.version} opacity={version.pruned ? 0.45 : 1}>
          <circle cx={x(index)} cy={30} r={version.active ? 9 : 6} fill={version.active ? 'var(--status-accent)' : 'var(--surface-card)'} stroke={version.active ? 'var(--status-accent)' : 'var(--text-tertiary)'} strokeWidth={2} strokeDasharray={version.pruned ? '3 2' : undefined} />
          <text x={x(index)} y={12} textAnchor="middle" fill="var(--text-primary)" style={{ fontSize: 'var(--t-small)', fontWeight: version.active ? 600 : 400 }}>
            v{version.version}
            {version.active ? ' · active' : ''}
          </text>
          <text x={x(index)} y={58} textAnchor="middle" fill="var(--text-secondary)" style={{ fontSize: 'var(--t-meta)' }}>
            {version.promoted}
          </text>
          <text x={x(index)} y={74} textAnchor="middle" fill="var(--text-tertiary)" style={{ fontSize: 'var(--t-meta)' }}>
            {version.pruned ? 'pruned' : `eval ${version.eval}`}
          </text>
        </g>
      ))}
    </svg>
  )
}
