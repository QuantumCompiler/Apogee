import { Icon } from '../../styles/Components/Icon'
import { useObserved } from '../../styles/Observation/useObserved'
import { thisMac } from '../ViewModels/ConnectionIndicator'
import type { ConnectionIndicator, LocalOnlyFace } from '../ViewModels/ConnectionIndicator'

/**
 * The window's connection (the Apple apps' APP-7a, drawn here first): the
 * toolbar across the top of the place -- the window's title, and the
 * indicator at its trailing edge with its menu -- the banner while the server
 * in use is lost, and what a place whose work is this Mac's own draws in
 * place of its content. Drawn only once a server is paired: with none, the
 * window is exactly today's.
 */

/** The toolbar: the window's title in its middle, the indicator at the trailing edge, its menu under it while open. */
export function ConnectionBar({ model, menuOpen, toggleMenu }: { readonly model: ConnectionIndicator; readonly menuOpen: boolean; readonly toggleMenu: () => void }) {
  useObserved(model)
  const face = model.face()
  if (!face.shown) return null
  const indicator = face.indicator
  return (
    <div role="toolbar" aria-label="Window" style={{ position: 'relative', zIndex: 25, flex: '0 0 34px', display: 'flex', alignItems: 'center', padding: '0 10px 0 16px', borderBottom: '1px solid var(--line-border)', background: 'var(--surface-sidebar)' }}>
      <span style={{ flex: '1 1 0' }} />
      <h1 style={{ margin: 0, fontSize: 'var(--t-small)', fontWeight: 600, color: 'var(--text-secondary)', whiteSpace: 'nowrap', overflow: 'hidden', textOverflow: 'ellipsis' }}>{face.title}</h1>
      <span style={{ flex: '1 1 0', display: 'flex', justifyContent: 'flex-end', position: 'relative' }}>
        <button
          type="button"
          className="hv"
          onClick={toggleMenu}
          aria-haspopup="menu"
          aria-expanded={menuOpen}
          aria-label={`Connection: ${indicator.label}`}
          style={{ display: 'inline-flex', alignItems: 'center', gap: 6, height: 24, padding: '0 8px', border: '1px solid var(--line-strong)', borderRadius: 'var(--radius-control)', background: 'var(--surface-card)', color: indicator.warning ? 'var(--status-warning)' : 'var(--text-primary)', fontSize: 'var(--t-small)', whiteSpace: 'nowrap' }}
        >
          <Icon name={indicator.icon} size={14} />
          {indicator.label}
        </button>
        {menuOpen ? <ConnectionMenu model={model} /> : null}
      </span>
    </div>
  )
}

/** The indicator's menu: This Mac and each server, the one in use checked; New Window on each; Connections…. */
export function ConnectionMenu({ model }: { readonly model: ConnectionIndicator }) {
  useObserved(model)
  const item = { display: 'flex', alignItems: 'center', gap: 8, width: '100%', height: 28, padding: '0 10px', border: 0, borderRadius: 'var(--radius-row)', background: 'transparent', color: 'var(--text-primary)', fontSize: 'var(--t-body)', textAlign: 'left' } as const
  return (
    <div role="menu" aria-label="Connection" style={{ position: 'absolute', top: 30, right: 0, zIndex: 30, minWidth: 240, padding: 5, border: '1px solid var(--line-strong)', borderRadius: 'var(--radius-menu)', background: 'var(--surface-card)', boxShadow: 'var(--shadow-menu)' }}>
      {model.face().menu.map((entry, index) => {
        if (entry.case === 'divider') return <div key={`divider-${index}`} role="separator" style={{ height: 1, margin: '5px 4px', background: 'var(--line-border)' }} />
        if (entry.case === 'choice')
          return (
            <button key={`choice-${entry.label}`} type="button" role="menuitemradio" aria-checked={entry.checked} className="hv" style={item} onClick={() => model.choose?.(entry.server)}>
              <span style={{ width: 14, display: 'inline-flex', color: 'var(--status-accent)' }}>{entry.checked ? <Icon name="check" size={14} /> : null}</span>
              {entry.label}
            </button>
          )
        if (entry.case === 'newWindow')
          return (
            <button key={`window-${entry.server}`} type="button" role="menuitem" className="hv" style={item} onClick={() => model.newWindow?.(entry.server)}>
              <span style={{ width: 14 }} />
              {entry.label}
            </button>
          )
        return (
          <button key="connections" type="button" role="menuitem" className="hv" style={item} onClick={() => model.openConnections?.()}>
            <span style={{ width: 14 }} />
            {entry.label}
          </button>
        )
      })}
    </div>
  )
}

/** The banner across the top of the place while the server in use is lost: not a modal, and never a fallback to this Mac. */
export function UnreachableBanner({ model }: { readonly model: ConnectionIndicator }) {
  useObserved(model)
  const banner = model.face().banner
  if (!banner.shown) return null
  return (
    <div role="alert" style={{ flex: '0 0 auto', display: 'flex', alignItems: 'center', gap: 14, padding: '10px 16px 10px 20px', borderBottom: '1px solid var(--line-border)', background: 'var(--surface-card)' }}>
      <Icon name="warning" size={16} style={{ flex: '0 0 auto', color: 'var(--status-warning)' }} />
      <div style={{ flex: '1 1 auto', minWidth: 0 }}>
        <div style={{ fontSize: 'var(--t-body)', fontWeight: 600 }}>{banner.title}</div>
        <div style={{ fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>{banner.text}</div>
      </div>
      <button type="button" className="btn" onClick={() => model.tryAgain?.()}>
        Try again
      </button>
      <button type="button" className="btn-g" onClick={() => model.choose?.(thisMac)}>
        Use this Mac
      </button>
    </div>
  )
}

/** A place whose work is this Mac's own, while a server is in use: said in words, never run here instead (7c retires it). */
export function OnThisMacOnly({ face, useThisMac }: { readonly face: LocalOnlyFace; readonly useThisMac: () => void }) {
  return (
    <div style={{ flex: '1 1 0', display: 'grid', placeItems: 'center', padding: 32 }}>
      <div style={{ maxWidth: 440, display: 'flex', flexDirection: 'column', alignItems: 'center', gap: 10, textAlign: 'center' }}>
        <Icon name="desktop" size={32} style={{ color: 'var(--text-tertiary)' }} />
        <h2 style={{ margin: 0, fontSize: 'var(--t-h2)', fontWeight: 600 }}>{face.title}</h2>
        <p style={{ margin: 0, fontSize: 'var(--t-body)', color: 'var(--text-secondary)' }}>{face.text}</p>
        <button type="button" className="btn-p" onClick={useThisMac} style={{ marginTop: 6 }}>
          {face.button}
        </button>
      </div>
    </div>
  )
}
