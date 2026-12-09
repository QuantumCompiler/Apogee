import type { MemberFace, PairFace, ScopeFace } from '../ViewModels/ServerWindowViewModel'

const row = { display: 'grid', gridTemplateColumns: '160px minmax(0, 1fr)', gap: 12, padding: '8px 0', borderBottom: '1px solid var(--line-border)' } as const

/**
 * The pairing sheet, the only place a code shows: the code, the QR the
 * Mac draws from the offer's payload (a labelled frame here -- the
 * prototype draws no QR, and never shows the payload), where to connect,
 * the pin a device checks, the expiry, and the sheet turning to Paired
 * when the pending pairing does.
 */
export function PairSheet({ face }: { readonly face: PairFace }) {
  if (face.step === 'older') return <p style={{ margin: 0, color: 'var(--text-secondary)' }}>{face.words}</p>
  return (
    <>
      <div style={{ display: 'flex', gap: 16, alignItems: 'center' }}>
        {face.qr ? (
          <div role="img" aria-label="QR code to scan" style={{ flex: '0 0 132px', height: 132, display: 'grid', placeItems: 'center', border: '1px dashed var(--line-strong)', borderRadius: 'var(--radius-card)', color: 'var(--text-tertiary)', fontSize: 'var(--t-tag)', textAlign: 'center' }}>
            QR code
            <br />
            drawn by the Mac
          </div>
        ) : null}
        <div style={{ minWidth: 0 }}>
          <div className="lbl">PAIRING CODE</div>
          <div className="mono" style={{ fontSize: 'var(--t-h2)', fontWeight: 600, letterSpacing: '0.06em' }}>
            {face.code}
          </div>
          <div style={{ color: 'var(--text-tertiary)' }}>{face.expiry}</div>
        </div>
      </div>
      <div>
        <div style={row}>
          <span>Connect to</span>
          <span className="mono" style={{ overflowWrap: 'anywhere' }}>
            {face.where}
          </span>
        </div>
        <div style={row}>
          <span>Certificate pin</span>
          <span className="mono" style={{ overflowWrap: 'anywhere', color: 'var(--text-secondary)' }}>
            {face.pin}
          </span>
        </div>
      </div>
      <p role="status" style={{ margin: 0, color: face.step === 'paired' ? 'var(--status-accent)' : 'var(--text-secondary)' }}>
        {face.words}
      </p>
    </>
  )
}

/** An app's scope, part by part in plain words: what it may use, and what it asks for beyond that. */
export function ScopeSheet({ face }: { readonly face: ScopeFace }) {
  return (
    <>
      <div>
        {face.rows.map((part) => (
          <div key={part.part} style={row}>
            <span style={{ fontWeight: 500 }}>{part.part}</span>
            <span style={{ minWidth: 0 }}>
              <span style={{ overflowWrap: 'anywhere' }}>{part.allowed}</span>
              {part.asks !== '' ? <span style={{ display: 'block', color: 'var(--status-warning)', overflowWrap: 'anywhere' }}>{part.asks}</span> : null}
            </span>
          </div>
        ))}
      </div>
      <p style={{ margin: 0, color: 'var(--text-secondary)' }}>{face.ceiling}</p>
    </>
  )
}

/** A member: their access part by part, devices, apps, what they keep, and Cloud API use against a limit. */
export function MemberSheet({ face }: { readonly face: MemberFace }) {
  return (
    <>
      <div>
        {face.access.map((part) => (
          <div key={part.part} style={row}>
            <span style={{ fontWeight: 500 }}>{part.part}</span>
            <span style={{ overflowWrap: 'anywhere' }}>{part.value}</span>
          </div>
        ))}
        <div style={row}>
          <span style={{ fontWeight: 500 }}>Devices</span>
          <span style={{ overflowWrap: 'anywhere' }}>{face.devices}</span>
        </div>
        <div style={row}>
          <span style={{ fontWeight: 500 }}>Apps</span>
          <span style={{ overflowWrap: 'anywhere' }}>{face.apps}</span>
        </div>
        <div style={row}>
          <span style={{ fontWeight: 500 }}>Keeps</span>
          <span style={{ overflowWrap: 'anywhere' }}>{face.kept}</span>
        </div>
      </div>
      {face.cloud ? (
        <div style={{ padding: '10px 12px', border: '1px solid var(--model-api)', borderRadius: 'var(--radius-card)' }}>
          <div style={{ fontWeight: 500, color: 'var(--model-api)' }}>Cloud API · billed</div>
          <div>{face.cloud.granted}</div>
          <div>{face.cloud.limit}</div>
          <div style={{ color: 'var(--model-api)' }}>{face.cloud.used}</div>
        </div>
      ) : null}
    </>
  )
}
