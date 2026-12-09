import type { CSSProperties } from 'react'
import type { ThemeService } from '../../styles/Appearance/ThemeService'
import { useObserved } from '../../styles/Observation/useObserved'
import type { PaneGlanceViewModel } from '../ViewModels/PaneGlanceViewModel'
import type { WebPageFace } from '../ViewModels/WebPageViewModel'
import type { ModFrame } from './WebPage'

const muted: CSSProperties = { margin: 0, fontSize: 'var(--t-small)', color: 'var(--text-secondary)', overflowWrap: 'anywhere' }
const meta: CSSProperties = { fontSize: 'var(--t-meta)', color: 'var(--text-tertiary)' }

/**
 * The mod's pane in Claude Code (design 2a; mod 3d builds it): the glance
 * -- whether Apogee's page runs, since when, its tabs and jobs, the binary
 * and channel it drives, Open, Copy link and Stop (Start when none runs),
 * the link with its token elided, and the widget's one line -- or, behind
 * the `pane` option, the old detailed pane. Drawn in a pane frame beside
 * the conversation, never in the Mac window.
 */
export function PaneGlance({ model, theme, frame }: { readonly model: PaneGlanceViewModel; readonly theme: ThemeService; readonly frame?: ModFrame | undefined }) {
  useObserved(model)
  useObserved(theme)
  const face = model.face()
  const style = {
    ...theme.style,
    height: frame ? frame.height : '100vh',
    display: 'flex',
    background: 'var(--surface-window)',
    color: 'var(--text-primary)',
    fontFamily: 'var(--font-ui)',
    fontSize: 'var(--t-body)',
    lineHeight: 1.5,
    WebkitFontSmoothing: 'antialiased',
  } as CSSProperties
  return (
    <div className="ap" data-theme={theme.theme} data-window="claude-pane" style={style}>
      <div aria-hidden="true" style={{ flex: '1 1 0', minWidth: 0, display: 'flex', flexDirection: 'column', justifyContent: 'flex-end', padding: 20, gap: 8 }}>
        <span style={meta}>Claude Code</span>
        <span style={{ height: 36, border: '1px solid var(--line-border)', borderRadius: 'var(--radius-control)' }} />
      </div>
      <aside aria-label="Apogee pane" style={{ flex: '0 0 var(--layout-inspector)', display: 'flex', flexDirection: 'column', borderLeft: '1px solid var(--line-border)', background: 'var(--surface-sidebar)', overflowY: 'auto' }}>
        <div style={{ display: 'flex', alignItems: 'center', gap: 8, padding: '12px 16px', borderBottom: '1px solid var(--line-border)' }}>
          <span style={{ fontWeight: 600, fontSize: 'var(--t-small)' }}>{face.title}</span>
          <span style={meta}>{face.classic ? 'pane: detailed' : 'pane: glance'}</span>
        </div>
        {face.classic ? <ClassicPane page={model.page.face()} setting={face.setting} /> : <Glance model={model} />}
      </aside>
    </div>
  )
}

function Glance({ model }: { readonly model: PaneGlanceViewModel }) {
  const face = model.face()
  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 12, padding: 16 }}>
      <p style={{ margin: 0, fontSize: 'var(--t-small)', fontWeight: 600 }}>{face.line}</p>
      <p role="status" style={{ ...muted, color: face.state === 'could-not-start' ? 'var(--status-error)' : face.state === 'running' ? 'var(--text-primary)' : 'var(--text-secondary)' }}>
        {face.status}
      </p>
      {face.tried.length > 0 ? (
        <ul style={{ margin: 0, paddingLeft: 18, fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>
          {face.tried.map((place) => (
            <li key={place.path}>
              <span className="mono" style={{ fontFamily: 'var(--font-mono)' }}>
                {place.path}
              </span>
              : {place.answered}
            </li>
          ))}
        </ul>
      ) : null}
      {face.facts.length > 0 ? (
        <dl style={{ margin: 0, display: 'grid', gridTemplateColumns: 'auto 1fr', gap: '4px 12px', fontSize: 'var(--t-small)' }}>
          {face.facts.map((fact) => (
            <div key={fact.label} style={{ display: 'contents' }}>
              <dt style={{ color: 'var(--text-tertiary)' }}>{fact.label}</dt>
              <dd style={{ margin: 0, overflowWrap: 'anywhere' }}>{fact.value}</dd>
            </div>
          ))}
        </dl>
      ) : null}
      {face.link !== undefined ? (
        <p className="mono" style={{ ...muted, fontFamily: 'var(--font-mono)' }}>
          {face.link}
        </p>
      ) : null}
      {face.acts.length > 0 ? (
        <div style={{ display: 'flex', gap: 8 }}>
          {face.acts.map((act) => (
            <button key={act.label} type="button" className={act.primary ? 'btn-p' : 'btn'} onClick={act.run}>
              {act.label}
            </button>
          ))}
        </div>
      ) : null}
      {face.said !== undefined ? <p style={muted}>{face.said}</p> : null}
      <p style={{ ...muted, ...meta }}>{face.setting}</p>
    </div>
  )
}

/**
 * The old detailed pane, as it is today, behind the `pane` option for
 * v0.2.4: the same documents the page reads, as lines -- the heading, then
 * each section's.
 */
export function ClassicPane({ page, setting }: { readonly page: WebPageFace; readonly setting: string }) {
  const line = (text: string, key: string, tone: 'heading' | 'plain' | 'dim' = 'plain') => (
    <div key={key} style={{ fontSize: tone === 'heading' ? 'var(--t-small)' : 'var(--t-meta)', fontWeight: tone === 'heading' ? 600 : 400, color: tone === 'dim' ? 'var(--text-tertiary)' : 'var(--text-primary)', overflowWrap: 'anywhere', marginTop: tone === 'heading' ? 8 : 0 }}>
      {text}
    </div>
  )
  const lines = [
    line(page.header.version, 'version', 'dim'),
    line('Roles', 'roles', 'heading'),
    ...page.roles.rows.map((role) => line(`${role.role}: ${role.backend}${role.from === '' ? '' : ` (${role.from})`}`, `role-${role.role}`)),
    line('Models', 'models', 'heading'),
    ...page.models.groups.flatMap((group) => group.rows.map((row) => line(`${row.name} · ${row.type} · ${row.state}`, `model-${group.title}-${row.name}-${row.model}`))),
    line('Training', 'training', 'heading'),
    line(page.training.empty ?? page.training.summary, 'training-summary'),
    ...page.training.recent.map((run) => line(`${run.id}: ${run.words}`, `run-${run.id}`, 'dim')),
    line('Versions', 'ledger', 'heading'),
    ...page.ledger.ledgers.map((ledger) => line(`${ledger.backend}: ${ledger.versions.map((version) => `v${version.version}${version.active ? ' (active)' : ''}`).join(', ')}`, `ledger-${ledger.backend}`)),
    line('Graphs', 'graphs', 'heading'),
    ...(page.graphs.empty !== undefined ? [line(page.graphs.empty, 'graphs-empty', 'dim')] : page.graphs.rows.map((graph) => line(`${graph.name}: ${graph.words}`, `graph-${graph.name}`))),
    line('Newest records', 'records', 'heading'),
    ...page.knowledge.rows.map((record) => line(record.decision, `record-${record.id}`)),
    ...(page.knowledge.more !== undefined ? [line(page.knowledge.more, 'more', 'dim')] : []),
  ]
  return (
    <div style={{ padding: 16, display: 'flex', flexDirection: 'column', gap: 2 }}>
      {lines}
      <p style={{ ...muted, ...meta, marginTop: 12 }}>{setting}</p>
    </div>
  )
}
