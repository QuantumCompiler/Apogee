import { Icon } from '../../styles/Components/Icon'
import { Segments } from '../../styles/Components/Segments'
import { useObserved } from '../../styles/Observation/useObserved'
import { SectionHeading } from '../Components/SettingRow'
import type { ConnectionsSettings, PairWay } from '../ViewModels/ConnectionsSettings'

const small = { height: 26, fontSize: 'var(--t-small)' } as const

/**
 * Connections (the Apple apps' APP-7a, drawn here first): where this app
 * runs Apogee. This Mac first, then each paired server in the order paired,
 * each with Use or In use; a server's Test, New Window and Forget…, and the
 * line Test leaves under it; Pair… under the list; and while nothing is
 * paired, the line saying how to start.
 */
export function ConnectionsPane({ model }: { readonly model: ConnectionsSettings }) {
  useObserved(model)
  const face = model.face()
  return (
    <>
      <p style={{ margin: '16px 0 6px', fontSize: 'var(--t-body)', color: 'var(--text-secondary)' }}>{face.lead}</p>
      <SectionHeading>CONNECTIONS</SectionHeading>
      {face.rows.map((row) => (
        <div key={row.id} style={{ display: 'grid', gridTemplateColumns: '18px minmax(0, 1fr) auto', gap: '6px 12px', alignItems: 'center', padding: '12px 0', borderBottom: '1px solid var(--line-border)' }}>
          <span style={{ display: 'grid', placeItems: 'center', color: 'var(--text-secondary)' }}>
            <Icon name={row.isServer ? 'server' : 'laptop'} size={14} />
          </span>
          <div style={{ minWidth: 0 }}>
            <div style={{ fontWeight: 500 }}>{row.name}</div>
            <div style={{ fontSize: 'var(--t-small)', color: 'var(--text-tertiary)', overflowWrap: 'anywhere' }}>{row.detail}</div>
          </div>
          <div style={{ display: 'flex', flexWrap: 'wrap', alignItems: 'center', gap: 6, justifyContent: 'flex-end' }}>
            {row.inUse ? (
              <span className="mono" style={{ display: 'inline-flex', alignItems: 'center', height: 20, padding: '0 8px', border: '1px solid var(--status-accent)', borderRadius: 'var(--radius-chip)', fontSize: 'var(--t-tag)', fontWeight: 600, color: 'var(--status-accent)' }}>
                In use
              </span>
            ) : (
              <button type="button" className="btn" onClick={() => model.use(row.id)} style={small}>
                Use
              </button>
            )}
            {row.isServer ? <ServerButtons model={model} id={row.id} /> : null}
          </div>
          {row.test.shown ? (
            <div role="status" style={{ gridColumn: '2 / -1', fontSize: 'var(--t-small)', color: row.test.ok ? 'var(--text-secondary)' : 'var(--status-error)', overflowWrap: 'anywhere' }}>
              {row.test.text}
            </div>
          ) : null}
        </div>
      ))}
      {face.empty !== '' ? <p style={{ margin: '12px 0 0', fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>{face.empty}</p> : null}
      <div style={{ marginTop: 14 }}>
        <button type="button" className="btn" onClick={() => model.openPair()}>
          Pair…
        </button>
      </div>
    </>
  )
}

/** A server's own buttons: Test, New Window, Forget…. */
function ServerButtons({ model, id }: { readonly model: ConnectionsSettings; readonly id: string }) {
  return (
    <>
      <button type="button" className="btn-g" onClick={() => void model.test(id)} style={small}>
        Test
      </button>
      <button type="button" className="btn-g" onClick={() => model.newWindow(id)} style={small}>
        New Window
      </button>
      <button type="button" className="btn-g" onClick={() => model.askToForget(id)} style={small}>
        Forget…
      </button>
    </>
  )
}

const ways: ReadonlyArray<readonly [PairWay, string]> = [
  ['code', 'Code'],
  ['qr', 'QR code'],
]

/**
 * The pair sheet's body (the shell's sheet host frames it, its title and
 * Cancel, Connect or Pair handed in by `app`): the code and the address, or
 * an image of the QR code; then the server's name and the pin's first
 * groups to compare with its start line. A refusal is said here, in the
 * danger color, and the sheet stays open.
 */
export function PairSheet({ model }: { readonly model: ConnectionsSettings }) {
  useObserved(model)
  const sheet = model.face().sheet
  const refusal = sheet.refusal !== '' ? (
    <p role="alert" style={{ margin: 0, fontSize: 'var(--t-small)', color: 'var(--status-error)', overflowWrap: 'anywhere' }}>
      {sheet.refusal}
    </p>
  ) : null
  if (sheet.step === 'compare') {
    return (
      <>
        <div style={{ fontSize: 'var(--t-body)', fontWeight: 600 }}>{sheet.server}</div>
        <div className="mono" style={{ fontSize: 'var(--t-body)' }}>
          {sheet.pin}
        </div>
        <p style={{ margin: 0, color: 'var(--text-secondary)' }}>{sheet.compare}</p>
        {refusal}
      </>
    )
  }
  return (
    <>
      <div>
        <Segments label="How to pair" options={ways} current={sheet.way} pick={(way) => model.setWay(way as PairWay)} />
      </div>
      {sheet.way === 'code' ? (
        <>
          <label style={{ display: 'grid', gap: 4 }}>
            <span style={{ fontWeight: 500 }}>Pairing code</span>
            <input className="inp mono" value={sheet.code} onChange={(event) => model.typeCode(event.target.value)} placeholder="XXXXX-XXXXX" autoComplete="off" spellCheck={false} />
          </label>
          <div style={{ display: 'grid', gridTemplateColumns: 'minmax(0, 1fr) 96px', gap: 10 }}>
            <label style={{ display: 'grid', gap: 4 }}>
              <span style={{ fontWeight: 500 }}>Address</span>
              <input className="inp" value={sheet.address} onChange={(event) => model.typeAddress(event.target.value)} placeholder="studio.local or 192.168.1.20" autoComplete="off" spellCheck={false} style={{ width: '100%', minWidth: 0, boxSizing: 'border-box' }} />
            </label>
            <label style={{ display: 'grid', gap: 4 }}>
              <span style={{ fontWeight: 500 }}>Port</span>
              <input className="inp mono" value={sheet.port} onChange={(event) => model.typePort(event.target.value)} inputMode="numeric" autoComplete="off" style={{ width: '100%', minWidth: 0, boxSizing: 'border-box' }} />
            </label>
          </div>
          <p style={{ margin: 0, color: 'var(--text-tertiary)' }}>{sheet.help}</p>
        </>
      ) : (
        <>
          <div
            onDragOver={(event) => event.preventDefault()}
            onDrop={(event) => {
              event.preventDefault()
              void model.chooseImage()
            }}
            style={{ display: 'grid', placeItems: 'center', gap: 10, padding: '22px 16px', border: '1px dashed var(--line-strong)', borderRadius: 'var(--radius-card)', color: 'var(--text-secondary)', textAlign: 'center' }}
          >
            <span>Drop a screenshot or photo of the QR code here</span>
            <button type="button" className="btn" onClick={() => void model.chooseImage()}>
              Choose an image…
            </button>
          </div>
          {sheet.read !== '' ? <p style={{ margin: 0, color: 'var(--text-primary)' }}>{sheet.read}</p> : null}
        </>
      )}
      {refusal}
    </>
  )
}
