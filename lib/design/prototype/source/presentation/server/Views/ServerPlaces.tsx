import type { ReactNode } from 'react'
import { Segments } from '../../styles/Components/Segments'
import type { Act, ActivityFace, AppsFace, AuditFace, DevicesFace, Fact, PeopleFace, ServerPlaceFace, ServerWindowViewModel } from '../ViewModels/ServerWindowViewModel'

const toneColor = { accent: 'var(--status-accent)', warning: 'var(--status-warning)', error: 'var(--status-error)', billed: 'var(--model-api)' } as const
const small = { height: 26, fontSize: 'var(--t-small)' } as const

/** A place's header: its title and what it is for. */
function Header({ title, lead }: { readonly title: string; readonly lead: string }) {
  return (
    <header style={{ padding: '22px 28px 8px' }}>
      <h1 style={{ margin: 0, fontSize: 'var(--t-h1)', fontWeight: 600 }}>{title}</h1>
      <p style={{ margin: '4px 0 0', color: 'var(--text-secondary)' }}>{lead}</p>
    </header>
  )
}

function Section({ heading, children }: { readonly heading: string; readonly children: ReactNode }) {
  return (
    <section aria-label={heading} style={{ padding: '10px 28px', maxWidth: 'var(--layout-media-content-max)' }}>
      <h2 className="lbl" style={{ margin: '8px 0 0', paddingBottom: 6, borderBottom: '1px solid var(--line-border)' }}>
        {heading.toUpperCase()}
      </h2>
      {children}
    </section>
  )
}

/** A fact's row: its name, then its value with a note under it, in its tone. */
function Facts({ facts }: { readonly facts: readonly Fact[] }) {
  return (
    <dl style={{ margin: 0 }}>
      {facts.map((fact, index) => (
        <div key={`${fact.label}-${index}`} style={{ display: 'grid', gridTemplateColumns: '200px minmax(0, 1fr)', gap: 16, padding: '10px 0', borderBottom: '1px solid var(--line-border)' }}>
          <dt style={{ fontWeight: 500 }}>{fact.label}</dt>
          <dd style={{ margin: 0, minWidth: 0 }}>
            <div style={{ color: fact.tone ? toneColor[fact.tone] : undefined, overflowWrap: 'anywhere' }}>{fact.value}</div>
            {fact.note ? <div style={{ fontSize: 'var(--t-small)', color: 'var(--text-tertiary)', overflowWrap: 'anywhere' }}>{fact.note}</div> : null}
          </dd>
        </div>
      ))}
    </dl>
  )
}

function Acts({ acts }: { readonly acts: readonly Act[] }) {
  if (acts.length === 0) return null
  return (
    <div style={{ display: 'flex', flexWrap: 'wrap', gap: 8, marginTop: 12 }}>
      {acts.map((act) => (
        <button key={act.label} type="button" className={act.primary ? 'btn-p' : 'btn'} onClick={act.run}>
          {act.label}
        </button>
      ))}
    </div>
  )
}

/** A place's fallback against an older apogee, or a failed read in the CLI's words: one line, never an empty place. */
function Fallback({ text }: { readonly text: string }) {
  return (
    <p role="note" style={{ maxWidth: 'var(--layout-media-content-max)', boxSizing: 'border-box', margin: '12px 28px', padding: '12px 14px', border: '1px solid var(--line-border)', borderRadius: 'var(--radius-card)', color: 'var(--text-secondary)', overflowWrap: 'anywhere' }}>
      {text}
    </p>
  )
}

function Honesty({ text }: { readonly text: string }) {
  return <p style={{ margin: '4px 28px 16px', fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>{text}</p>
}

/** Server: running or stopped, the background service, how clients connect, and a change waiting for a restart. */
export function ServerStatusPlace({ face }: { readonly face: ServerPlaceFace }) {
  return (
    <>
      <Header title="Server" lead="This Mac’s Apogee server: whether it runs, how it starts, and how clients connect." />
      {face.fallback !== undefined ? (
        <>
          <Fallback text={face.fallback} />
          {face.olderPlaces.length > 0 ? (
            <Section heading="Against this apogee">
              <Facts facts={face.olderPlaces} />
            </Section>
          ) : null}
        </>
      ) : (
        <>
          <Section heading="Status">
            <Facts facts={face.status} />
            <Acts acts={face.acts} />
          </Section>
          {face.pending.length > 0 ? (
            <Section heading="Waiting for a restart">
              <Facts facts={face.pending} />
              <p style={{ margin: '8px 0 0', fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>Applied now: what a reload could apply. These need the server restarted.</p>
            </Section>
          ) : null}
          <Section heading="Background service">
            <Facts facts={face.service.facts} />
            <Acts acts={face.service.acts} />
            {face.service.line !== '' ? <p style={{ margin: '8px 0 0', fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>{face.service.line}</p> : null}
          </Section>
          <Section heading="How clients connect">
            <Facts facts={face.connect} />
            <p style={{ margin: '8px 0 0', fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>Each change is apogee config set serve.‹key›, read back here, and says whether it applied now or needs a restart.</p>
          </Section>
        </>
      )}
    </>
  )
}

/** Devices: the paired devices, the pending pairings, Pair…, Revoke… and the admin mark. */
export function DevicesPlace({ face }: { readonly face: DevicesFace }) {
  return (
    <>
      <Header title="Devices" lead="The devices paired with this server. A device pairs at this Mac, with a code that shows only here." />
      {face.fallback !== undefined ? (
        <Fallback text={face.fallback} />
      ) : (
        <Section heading="Paired">
          {face.rows.map((row) => (
            <div key={row.name} style={{ display: 'grid', gridTemplateColumns: 'minmax(0, 1fr) auto', gap: '4px 12px', alignItems: 'center', padding: '12px 0', borderBottom: '1px solid var(--line-border)' }}>
              <div style={{ minWidth: 0 }}>
                <div style={{ fontWeight: 500 }}>
                  {row.name}
                  {row.admin ? (
                    <span className="mono" style={{ marginLeft: 8, padding: '1px 6px', border: '1px solid var(--status-accent)', borderRadius: 'var(--radius-chip)', fontSize: 'var(--t-tag)', color: 'var(--status-accent)' }}>
                      May administer
                    </span>
                  ) : null}
                </div>
                <div style={{ fontSize: 'var(--t-small)', color: 'var(--text-tertiary)' }}>
                  {row.detail}
                  {row.apps.length > 0 ? ` · apps: ${row.apps.join(', ')}` : ''}
                </div>
              </div>
              <div style={{ display: 'flex', gap: 6 }}>
                {row.admin ? null : (
                  <button type="button" className="btn-g" onClick={row.mark} style={small}>
                    May administer…
                  </button>
                )}
                <button type="button" className="btn-g" onClick={row.revoke} style={small}>
                  Revoke…
                </button>
              </div>
            </div>
          ))}
          {face.pending.map((row) => (
            <div key={row.id} style={{ padding: '10px 0', borderBottom: '1px solid var(--line-border)', color: 'var(--status-warning)', fontSize: 'var(--t-small)' }}>
              {row.words}
            </div>
          ))}
          {face.empty !== '' ? <p style={{ margin: '12px 0 0', color: 'var(--text-secondary)' }}>{face.empty}</p> : null}
          <div style={{ marginTop: 14 }}>
            <button type="button" className="btn" onClick={face.pair}>
              Pair…
            </button>
          </div>
        </Section>
      )}
    </>
  )
}

/** Apps: each app, its device, its scope in plain words and what it asks for beyond it. */
export function AppsPlace({ face }: { readonly face: AppsFace }) {
  return (
    <>
      <Header title="Apps" lead="The apps paired with this server, each held to the scope you approved, never past its person’s access." />
      {face.fallback !== undefined ? (
        <Fallback text={face.fallback} />
      ) : (
        <Section heading="Paired">
          {face.rows.map((row) => (
            <div key={row.name} style={{ display: 'grid', gridTemplateColumns: 'minmax(0, 1fr) auto', gap: '4px 12px', alignItems: 'center', padding: '12px 0', borderBottom: '1px solid var(--line-border)' }}>
              <div style={{ minWidth: 0 }}>
                <div style={{ fontWeight: 500 }}>{row.name}</div>
                <div style={{ fontSize: 'var(--t-small)', color: 'var(--text-tertiary)' }}>{row.detail}</div>
                <div style={{ fontSize: 'var(--t-small)', color: 'var(--text-secondary)', overflowWrap: 'anywhere' }}>{row.may}</div>
                {row.asks !== '' ? <div style={{ fontSize: 'var(--t-small)', color: 'var(--status-warning)', overflowWrap: 'anywhere' }}>{row.asks}</div> : null}
              </div>
              <div style={{ display: 'flex', gap: 6 }}>
                <button type="button" className="btn-g" onClick={row.open} style={small}>
                  Scope…
                </button>
                <button type="button" className="btn-g" onClick={row.revoke} style={small}>
                  Revoke…
                </button>
              </div>
            </div>
          ))}
          {face.empty !== '' ? <p style={{ margin: '12px 0 0', color: 'var(--text-secondary)' }}>{face.empty}</p> : null}
        </Section>
      )}
    </>
  )
}

/** Activity: who is connected, what runs, use per credential; metadata only. */
export function ActivityPlace({ face }: { readonly face: ActivityFace }) {
  return (
    <>
      <Header title="Activity" lead="Who is connected now, what each is running, and how much each has used." />
      {face.fallback !== undefined ? (
        <Fallback text={face.fallback} />
      ) : (
        <>
          <Honesty text={face.honesty} />
          <Section heading={face.since}>
            {face.rows.map((row) => (
              <div key={`${row.kind}-${row.name}`} style={{ padding: '12px 0', borderBottom: '1px solid var(--line-border)' }}>
                <div style={{ display: 'flex', gap: 8, alignItems: 'baseline' }}>
                  <span style={{ fontWeight: 500 }}>{row.name}</span>
                  <span style={{ fontSize: 'var(--t-small)', color: 'var(--text-tertiary)' }}>{row.kind}</span>
                  <span style={{ marginLeft: 'auto', fontSize: 'var(--t-small)', color: row.connected ? 'var(--status-accent)' : 'var(--text-tertiary)' }}>{row.state}</span>
                </div>
                {row.running.map((line) => (
                  <div key={line} style={{ fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>
                    {line}
                  </div>
                ))}
                <div style={{ fontSize: 'var(--t-small)', color: 'var(--text-tertiary)' }}>{row.requests}</div>
                {row.use.map((use) => (
                  <div key={use.text} style={{ fontSize: 'var(--t-small)', color: use.billed ? 'var(--model-api)' : 'var(--text-secondary)' }}>
                    {use.text}
                    {use.billed ? ' · Cloud API · billed' : ''}
                  </div>
                ))}
              </div>
            ))}
          </Section>
        </>
      )}
    </>
  )
}

const auditWho: ReadonlyArray<readonly [string, string]> = [
  ['everyone', 'Everyone'],
  ['local', 'This Mac'],
  ['device', 'Devices'],
  ['app', 'Apps'],
]

/** Audit: newest first, who did what to what and when, filtered by who; read-only. */
export function AuditPlace({ face, pick }: { readonly face: AuditFace; readonly pick: (who: ServerWindowViewModel['auditWho']) => void }) {
  return (
    <>
      <Header title="Audit" lead="Who changed, approved or used what, and when." />
      {face.fallback !== undefined ? (
        <Fallback text={face.fallback} />
      ) : (
        <>
          <div style={{ padding: '6px 28px' }}>
            <Segments label="Who" options={auditWho} current={face.who} pick={(who) => pick(who as ServerWindowViewModel['auditWho'])} />
          </div>
          <Honesty text={face.keeps} />
          <Section heading="Newest first">
            <table style={{ width: '100%', borderCollapse: 'collapse', fontSize: 'var(--t-small)' }}>
              <thead>
                <tr style={{ textAlign: 'left', color: 'var(--text-tertiary)' }}>
                  <th style={{ padding: '6px 8px 6px 0', fontWeight: 500 }}>When</th>
                  <th style={{ padding: '6px 8px', fontWeight: 500 }}>Who</th>
                  <th style={{ padding: '6px 8px', fontWeight: 500 }}>What</th>
                  <th style={{ padding: '6px 0 6px 8px', fontWeight: 500 }}>Outcome</th>
                </tr>
              </thead>
              <tbody>
                {face.rows.map((row, index) => (
                  <tr key={`${row.time}-${index}`} style={{ borderTop: '1px solid var(--line-border)' }}>
                    <td className="mono" style={{ padding: '6px 8px 6px 0', color: 'var(--text-secondary)' }}>
                      {row.time}
                    </td>
                    <td style={{ padding: '6px 8px' }}>{row.who}</td>
                    <td style={{ padding: '6px 8px', overflowWrap: 'anywhere' }}>
                      {row.what}
                      {row.billed ? <span style={{ color: 'var(--model-api)' }}> · billed</span> : null}
                    </td>
                    <td style={{ padding: '6px 0 6px 8px', color: row.refused ? 'var(--status-warning)' : 'var(--text-secondary)' }}>{row.outcome}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          </Section>
        </>
      )}
    </>
  )
}

/** People: the owner first, then each member, with their devices, apps and use against a limit. */
export function PeoplePlace({ face }: { readonly face: PeopleFace }) {
  return (
    <>
      <Header title="People" lead="Who uses this server, and what each may use. The owner sees each member’s metadata, never their contents." />
      {face.fallback !== undefined ? (
        <Fallback text={face.fallback} />
      ) : (
        <>
          <Honesty text={face.honesty} />
          <Section heading="People">
            {face.rows.map((row) => (
              <div key={row.name} style={{ display: 'grid', gridTemplateColumns: 'minmax(0, 1fr) auto', gap: '4px 12px', alignItems: 'center', padding: '12px 0', borderBottom: '1px solid var(--line-border)' }}>
                <div style={{ minWidth: 0 }}>
                  <div style={{ fontWeight: 500 }}>{row.name}</div>
                  <div style={{ fontSize: 'var(--t-small)', color: 'var(--text-tertiary)' }}>{row.standing}</div>
                  <div style={{ fontSize: 'var(--t-small)', color: 'var(--text-secondary)', overflowWrap: 'anywhere' }}>{row.devices}</div>
                  {row.use !== '' ? <div style={{ fontSize: 'var(--t-small)', color: row.billed ? 'var(--model-api)' : 'var(--text-secondary)' }}>{row.use}</div> : null}
                </div>
                <div style={{ display: 'flex', gap: 6 }}>
                  {row.owner ? null : (
                    <button type="button" className="btn-g" onClick={row.open} style={small}>
                      Open
                    </button>
                  )}
                  {row.remove ? (
                    <button type="button" className="btn-g" onClick={row.remove} style={small}>
                      Remove…
                    </button>
                  ) : null}
                </div>
              </div>
            ))}
            <p style={{ margin: '12px 0 0', fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>{face.add}</p>
          </Section>
        </>
      )}
    </>
  )
}
