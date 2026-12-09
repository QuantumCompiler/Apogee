import { useObserved } from '../../styles/Observation/useObserved'
import { apogeeMenu } from '../ViewModels/ServerWindowViewModel'
import type { ServerWindowViewModel } from '../ViewModels/ServerWindowViewModel'

/** One Apogee menu, open: its items and keys, the server window's item marked. */
function Menu({ heading, serves, here }: { readonly heading: string; readonly serves: boolean; readonly here: boolean }) {
  return (
    <figure aria-label={heading} style={{ margin: 0 }}>
      <figcaption style={{ marginBottom: 6, fontSize: 'var(--t-small)', color: here ? 'var(--text-primary)' : 'var(--text-tertiary)', fontWeight: here ? 600 : 400 }}>
        {heading}
        {here ? ' · this Mac' : ''}
      </figcaption>
      <ul role="menu" style={{ width: 240, margin: 0, padding: 5, listStyle: 'none', border: '1px solid var(--line-strong)', borderRadius: 'var(--radius-card)', background: 'var(--surface-card)', boxShadow: 'var(--shadow-dialog)' }}>
        {apogeeMenu(serves).map((item) => (
          <li
            key={item.label}
            role="menuitem"
            style={{ display: 'flex', gap: 12, padding: '4px 10px', borderRadius: 'var(--radius-row)', background: item.server ? 'var(--surface-selection)' : 'transparent', fontSize: 'var(--t-dense)' }}
          >
            <span style={{ flex: '1 1 auto' }}>{item.label}</span>
            <span className="mono" style={{ color: 'var(--text-tertiary)', fontSize: 'var(--t-meta)' }}>
              {item.keys}
            </span>
          </li>
        ))}
      </ul>
    </figure>
  )
}

/**
 * The way in (APP-10a): the harness window's Apogee menu, open, on a Mac
 * that serves and on one that doesn't -- "Apogee Server…" (⌥⌘S) shows
 * only where the local CLI says this Mac serves. This Mac's menu is the
 * one the window's read found.
 */
export function ApogeeMenu({ model }: { readonly model: ServerWindowViewModel }) {
  useObserved(model)
  return (
    <div data-menu="apogee" style={{ position: 'absolute', top: 12, right: 16, zIndex: 60, display: 'flex', gap: 24, padding: 14, border: '1px solid var(--line-border)', borderRadius: 'var(--radius-card)', background: 'var(--surface-window)', color: 'var(--text-primary)', fontFamily: 'var(--font-ui)', fontSize: 'var(--t-body)', lineHeight: 1.5 }}>
      <Menu heading="On a Mac that serves" serves={true} here={model.serves} />
      <Menu heading="On a Mac that doesn’t" serves={false} here={!model.serves} />
    </div>
  )
}
