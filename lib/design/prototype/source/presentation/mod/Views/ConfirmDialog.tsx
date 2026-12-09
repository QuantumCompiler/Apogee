import { useEffect, useRef } from 'react'
import type { ConfirmFace } from '../ViewModels/WebPageViewModel'

/**
 * The confirmation dialog (design 2a; mod 3c builds it): a real modal over
 * the page -- what the command does, Promote's backend pick, then the exact
 * command in the code face -- with Run it and Cancel, focus on Cancel, Esc
 * cancelling.
 */
export function ConfirmDialog({ face }: { readonly face: ConfirmFace }) {
  const cancel = useRef<HTMLButtonElement>(null)
  useEffect(() => {
    cancel.current?.focus({ preventScroll: true })
  }, [face.plan.kind])
  const plan = face.plan
  return (
    <div style={{ position: 'absolute', inset: 0, zIndex: 70, display: 'grid', placeItems: 'center', padding: 24, background: 'var(--scrim-modal)' }}>
      <div
        role="dialog"
        aria-modal="true"
        aria-labelledby="confirm-title"
        onKeyDown={(event) => {
          if (event.key !== 'Escape') return
          event.stopPropagation()
          face.cancel()
        }}
        style={{ width: 'min(var(--layout-dialog-download), 100%)', padding: 22, border: '1px solid var(--line-strong)', borderRadius: 'var(--radius-dialog)', background: 'var(--surface-card)', boxShadow: 'var(--shadow-dialog)', display: 'flex', flexDirection: 'column', gap: 14 }}
      >
        <h2 id="confirm-title" style={{ margin: 0, fontSize: 'var(--t-h3)', fontWeight: 600 }}>
          {plan.title}
        </h2>
        <p style={{ margin: 0, fontSize: 'var(--t-body)', color: 'var(--text-secondary)' }}>{plan.does}</p>
        {face.pick ? (
          <label style={{ display: 'flex', alignItems: 'center', gap: 10, fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>
            {face.pick.label}
            <select value={face.pick.chosen} onChange={(event) => face.pick?.choose(event.target.value)} style={{ height: 'var(--control-button)', padding: '0 8px', border: '1px solid var(--line-strong)', borderRadius: 'var(--radius-control)', background: 'var(--surface-control)', color: 'var(--text-primary)', fontSize: 'var(--t-dense)' }}>
              {face.pick.options.map((option) => (
                <option key={option} value={option}>
                  {option}
                </option>
              ))}
            </select>
          </label>
        ) : null}
        <div>
          <div style={{ fontSize: 'var(--t-meta)', color: 'var(--text-tertiary)', marginBottom: 4 }}>Runs exactly</div>
          <code className="mono" style={{ display: 'block', padding: '10px 12px', borderRadius: 'var(--radius-control)', background: 'var(--surface-code)', fontFamily: 'var(--font-mono)', fontSize: 'var(--t-small)', overflowWrap: 'anywhere' }}>
            {plan.command}
          </code>
        </div>
        <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
          <button ref={cancel} type="button" className="btn-g" onClick={face.cancel}>
            {plan.cancelLabel}
          </button>
          <button type="button" className="btn-p" onClick={face.run}>
            {plan.runLabel}
          </button>
        </div>
      </div>
    </div>
  )
}
