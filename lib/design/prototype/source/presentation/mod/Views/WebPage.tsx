import { useEffect, useRef } from 'react'
import type { CSSProperties, ReactNode } from 'react'
import type { ThemeService } from '../../styles/Appearance/ThemeService'
import { useObserved } from '../../styles/Observation/useObserved'
import { webKeys, webWords } from '../Models/WebWords'
import type { WebSection } from '../Models/WebWords'
import type { SectionState, WebPageFace, WebPageViewModel } from '../ViewModels/WebPageViewModel'
import { ConfirmDialog } from './ConfirmDialog'
import { EmbeddedGraph } from './EmbeddedGraph'
import { LedgerTimeline } from './LedgerTimeline'
import { LossChart } from './LossChart'

/** A gallery frame the page is drawn in: its size and whether it takes the page's keys. */
export interface ModFrame {
  readonly width: number
  readonly height: number
  readonly keys: boolean
}

const muted: CSSProperties = { margin: 0, fontSize: 'var(--t-small)', color: 'var(--text-secondary)', overflowWrap: 'anywhere' }
const meta: CSSProperties = { fontSize: 'var(--t-meta)', color: 'var(--text-tertiary)' }
const row: CSSProperties = { display: 'flex', alignItems: 'baseline', gap: 12, padding: '6px 0', borderTop: '1px solid var(--line-border)' }

/**
 * Apogee's browser page (design 2a; mod 3b, 3c and 3e build it), drawn in
 * a browser tab -- its tab and address bar, no window chrome, no sidebar,
 * none of the Mac's keys: the header (the binary's version and channel,
 * Read again on `r`), then one column of the pane's sections in its order,
 * `1`–`7` going to each, `/` to the search; the dialog a real modal. Only
 * what a plain page with SVG and no library can draw.
 */
export function WebPage({ model, theme, frame }: { readonly model: WebPageViewModel; readonly theme: ThemeService; readonly frame?: ModFrame | undefined }) {
  useObserved(model)
  useObserved(theme)
  const keys = frame?.keys ?? true
  const scroller = useRef<HTMLDivElement>(null)
  const search = useRef<HTMLInputElement>(null)
  useEffect(() => {
    if (!keys) return
    const onKey = (event: KeyboardEvent) => {
      if (event.metaKey || event.ctrlKey || event.altKey) return
      const target = event.target as HTMLElement | null
      if (target && (target.tagName === 'INPUT' || target.tagName === 'SELECT' || target.tagName === 'TEXTAREA')) return
      if (model.face().confirm) return
      if (event.key === webKeys.readAgain) {
        event.preventDefault()
        void model.readAgain()
      } else if (event.key === webKeys.search) {
        event.preventDefault()
        search.current?.focus()
      } else if (/^[1-7]$/.test(event.key)) {
        event.preventDefault()
        scroller.current?.querySelector(`[data-section-key="${event.key}"]`)?.scrollIntoView({ block: 'start' })
      }
    }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [model, keys])
  const face = model.face()
  const style = {
    ...theme.style,
    height: frame ? frame.height : '100vh',
    display: 'flex',
    flexDirection: 'column',
    position: 'relative',
    overflow: 'hidden',
    background: 'var(--surface-window)',
    color: 'var(--text-primary)',
    fontFamily: 'var(--font-ui)',
    fontSize: 'var(--t-body)',
    lineHeight: 1.5,
    WebkitFontSmoothing: 'antialiased',
  } as CSSProperties
  return (
    <div className="ap" data-theme={theme.theme} data-window="browser" style={style}>
      <BrowserChrome title={face.tab.title} address={face.tab.address} />
      <div ref={scroller} style={{ flex: '1 1 0', overflowY: 'auto' }}>
        <main style={{ maxWidth: 'var(--layout-conversation-max)', margin: '0 auto', padding: '20px 28px 40px', display: 'flex', flexDirection: 'column', gap: 22 }}>
          <header style={{ display: 'flex', alignItems: 'center', gap: 14 }}>
            <div style={{ flex: '1 1 auto', minWidth: 0 }}>
              <h1 style={{ margin: 0, fontSize: 'var(--t-h1)', fontWeight: 600 }}>{face.header.title}</h1>
              <p style={muted}>
                {face.header.version}
                {face.header.build === '' ? '' : ` · ${face.header.build}`}
              </p>
            </div>
            <button type="button" className="btn" onClick={face.header.readAgain.run} aria-keyshortcuts="r">
              {face.header.reading ? 'Reading…' : face.header.readAgain.label}
              <span className="mono" style={meta}>
                {face.header.keys}
              </span>
            </button>
          </header>
          {face.sections.map((section) => (
            <section key={section.section} aria-labelledby={`section-${section.section}`} data-section-key={section.key} style={{ display: 'flex', flexDirection: 'column', gap: 8 }}>
              <div style={{ display: 'flex', alignItems: 'baseline', gap: 10 }}>
                <h2 id={`section-${section.section}`} style={{ margin: 0, fontSize: 'var(--t-h3)', fontWeight: 600 }}>
                  {section.title}
                </h2>
                <span className="mono" style={meta}>
                  {section.key}
                </span>
                {section.read ? (
                  <span className="mono" style={{ ...meta, marginLeft: 'auto' }}>
                    {section.read}
                  </span>
                ) : null}
              </div>
              <SectionBody section={section.section} state={section.state} face={face} search={search} model={model} />
            </section>
          ))}
        </main>
      </div>
      {face.toast !== undefined ? (
        <div role="status" style={{ position: 'absolute', left: '50%', bottom: 22, transform: 'translateX(-50%)', maxWidth: 'min(640px, 90%)', display: 'flex', alignItems: 'center', gap: 12, padding: '10px 14px', border: '1px solid var(--line-strong)', borderRadius: 'var(--radius-card)', background: 'var(--surface-card)', boxShadow: 'var(--shadow-toast)', fontSize: 'var(--t-small)' }}>
          <span className="mono" style={{ fontFamily: 'var(--font-mono)', overflowWrap: 'anywhere' }}>
            {face.toast}
          </span>
          <button type="button" className="btn-g" onClick={() => model.dismissToast()}>
            Dismiss
          </button>
        </div>
      ) : null}
      {face.confirm ? <ConfirmDialog face={face.confirm} /> : null}
    </div>
  )
}

/** The browser around the page: one tab, the address bar. Drawn, not real: nothing here is a control. */
function BrowserChrome({ title, address }: { readonly title: string; readonly address: string }) {
  return (
    <div aria-hidden="true" style={{ flex: '0 0 auto', background: 'var(--surface-sidebar)', borderBottom: '1px solid var(--line-border)' }}>
      <div style={{ display: 'flex', alignItems: 'flex-end', gap: 8, padding: '8px 12px 0' }}>
        <span style={{ display: 'flex', gap: 8, padding: '0 8px 10px 4px' }}>
          {['close', 'minimize', 'zoom'].map((light) => (
            <span key={light} style={{ width: 12, height: 12, borderRadius: 'var(--radius-dot)', background: `var(--window-${light})` }} />
          ))}
        </span>
        <span style={{ padding: '6px 14px', borderRadius: 'var(--radius-row) var(--radius-row) 0 0', background: 'var(--surface-window)', fontSize: 'var(--t-small)', minWidth: 160 }}>{title}</span>
      </div>
      <div style={{ display: 'flex', alignItems: 'center', gap: 10, padding: '6px 12px', background: 'var(--surface-window)' }}>
        <span style={{ ...meta, letterSpacing: 2 }}>‹ ›</span>
        <span className="mono" style={{ flex: '1 1 auto', padding: '4px 12px', borderRadius: 'var(--radius-control)', background: 'var(--surface-control)', fontFamily: 'var(--font-mono)', fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>
          {address}
        </span>
      </div>
    </div>
  )
}

/** A section's state before its body: being read, failed, too old, or shown with the stale lead. */
function SectionBody({ section, state, face, search, model }: { readonly section: WebSection; readonly state: SectionState; readonly face: WebPageFace; readonly search: React.RefObject<HTMLInputElement | null>; readonly model: WebPageViewModel }): ReactNode {
  if (state.case === 'reading') return <p style={muted}>{state.words}</p>
  if (state.case === 'failed') return <p style={{ ...muted, color: 'var(--status-error)' }}>{state.words}</p>
  if (state.case === 'older')
    return (
      <div style={{ display: 'flex', flexDirection: 'column', gap: 4 }}>
        <p style={{ ...muted, color: 'var(--status-warning)' }}>{state.words}</p>
        <p className="mono" style={{ ...muted, fontFamily: 'var(--font-mono)', fontSize: 'var(--t-meta)' }}>
          {state.update}
        </p>
      </div>
    )
  return (
    <>
      {state.stale !== undefined ? <p style={{ ...muted, color: 'var(--status-warning)' }}>{state.stale}</p> : null}
      <Body section={section} face={face} search={search} model={model} />
    </>
  )
}

function Body({ section, face, search, model }: { readonly section: WebSection; readonly face: WebPageFace; readonly search: React.RefObject<HTMLInputElement | null>; readonly model: WebPageViewModel }): ReactNode {
  switch (section) {
    case 'jobs':
      return face.jobs.rows.length === 0 ? (
        <p style={muted}>{face.jobs.empty}</p>
      ) : (
        <div>
          {face.jobs.rows.map((job) => (
            <div key={job.command} style={row}>
              <span style={{ fontSize: 'var(--t-small)', color: 'var(--status-accent)' }}>{job.what}</span>
              <span className="mono" style={meta}>
                {job.command}
              </span>
            </div>
          ))}
        </div>
      )
    case 'roles':
      return (
        <div>
          {face.roles.lead !== undefined ? <p style={muted}>{face.roles.lead}</p> : null}
          {face.roles.rows.map((role) => (
            <div key={role.role} style={row}>
              <span style={{ flex: '0 0 120px', fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>{role.role}</span>
              <span className={face.roles.lead === undefined ? undefined : 'mono'} style={{ fontSize: 'var(--t-small)', ...(face.roles.lead === undefined ? {} : { fontFamily: 'var(--font-mono)', whiteSpace: 'pre' }) }}>
                {role.backend}
              </span>
              <span style={meta}>{role.from}</span>
            </div>
          ))}
        </div>
      )
    case 'models':
      return face.models.empty !== undefined ? (
        <p style={muted}>{face.models.empty}</p>
      ) : (
        <div style={{ display: 'flex', flexDirection: 'column', gap: 10 }}>
          {face.models.groups.map((group) => (
            <div key={group.title}>
              <div style={{ ...meta, textTransform: 'uppercase', letterSpacing: 'var(--label-tracking)' }}>{group.title}</div>
              {group.rows.map((model_) => (
                <div key={`${model_.name}-${model_.model}`} style={row}>
                  <span style={{ flex: '0 0 200px', fontSize: 'var(--t-small)', overflowWrap: 'anywhere' }}>{model_.name}</span>
                  <span style={{ flex: '0 0 120px', ...meta }}>{model_.type}</span>
                  <span style={{ flex: '1 1 auto', fontSize: 'var(--t-small)', color: 'var(--text-secondary)', overflowWrap: 'anywhere' }}>
                    {model_.model}
                    {model_.note === undefined ? '' : ` · ${model_.note}`}
                  </span>
                  <span style={{ ...meta, color: model_.state === 'ok' ? 'var(--text-tertiary)' : 'var(--status-warning)' }}>{model_.state}</span>
                </div>
              ))}
            </div>
          ))}
        </div>
      )
    case 'training': {
      const training = face.training
      return (
        <div style={{ display: 'flex', flexDirection: 'column', gap: 8 }}>
          {training.empty !== undefined ? <p style={muted}>{training.empty}</p> : <p style={muted}>{training.summary}</p>}
          {training.live ? <Live face={training} /> : null}
          {training.pipeline !== undefined ? <p style={muted}>{training.pipeline}</p> : null}
          {training.empty === undefined ? <p style={muted}>{training.cycle}</p> : null}
          {training.recent.length > 0 ? (
            <div>
              <div style={meta}>Recent runs</div>
              {training.recent.map((run) => (
                <div key={run.id} style={{ ...row, alignItems: 'center' }}>
                  <span className="mono" style={{ flex: '0 0 200px', fontFamily: 'var(--font-mono)', fontSize: 'var(--t-small)' }}>
                    {run.id}
                  </span>
                  <span style={{ flex: '1 1 auto', fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>{run.words}</span>
                  {run.promote ? (
                    <button type="button" className="btn" onClick={run.promote.run}>
                      {run.promote.label}
                    </button>
                  ) : null}
                </div>
              ))}
            </div>
          ) : null}
        </div>
      )
    }
    case 'ledger':
      return face.ledger.empty !== undefined ? (
        <p style={muted}>{face.ledger.empty}</p>
      ) : (
        <div style={{ display: 'flex', flexDirection: 'column', gap: 12 }}>
          {face.ledger.ledgers.map((ledger) => (
            <div key={ledger.backend} style={{ padding: 14, border: '1px solid var(--line-border)', borderRadius: 'var(--radius-card)', background: 'var(--surface-card)' }}>
              <div style={{ display: 'flex', alignItems: 'center', gap: 10, marginBottom: 6 }}>
                <span style={{ fontWeight: 600, fontSize: 'var(--t-small)' }}>{ledger.backend}</span>
                {ledger.rollBack ? (
                  <button type="button" className="btn" style={{ marginLeft: 'auto' }} onClick={ledger.rollBack.run}>
                    {ledger.rollBack.label}
                  </button>
                ) : null}
              </div>
              <LedgerTimeline ledger={ledger} />
            </div>
          ))}
        </div>
      )
    case 'graphs': {
      const graphs = face.graphs
      const opened = graphs.opened
      return graphs.empty !== undefined ? (
        <p style={muted}>{graphs.empty}</p>
      ) : (
        <div style={{ display: 'flex', flexDirection: 'column', gap: 10 }}>
          {graphs.rows.map((graph) => (
            <div key={graph.name} style={{ ...row, alignItems: 'center' }}>
              <span style={{ flex: '0 0 120px', fontSize: 'var(--t-small)', fontWeight: 600 }}>{graph.name}</span>
              <span style={{ flex: '1 1 auto', fontSize: 'var(--t-small)', color: 'var(--text-secondary)', overflowWrap: 'anywhere' }}>{graph.words}</span>
              {opened?.name === graph.name ? (
                <button type="button" className="btn-g" onClick={() => model.closeGraph()}>
                  Close
                </button>
              ) : (
                <button type="button" className="btn" onClick={graph.open.run}>
                  {graph.open.label}
                </button>
              )}
            </div>
          ))}
          {opened ? (
            <div style={{ display: 'flex', flexDirection: 'column', gap: 8 }}>
              <p style={{ margin: 0, fontSize: 'var(--t-body)' }}>{opened.summary}</p>
              {opened.facts !== '' ? <p style={muted}>{opened.facts}</p> : null}
              {opened.hubs.length > 0 ? (
                <ul style={{ margin: 0, paddingLeft: 18, fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>
                  {opened.hubs.map((hub) => (
                    <li key={hub}>{hub}</li>
                  ))}
                </ul>
              ) : null}
              {opened.page !== undefined ? <EmbeddedGraph page={opened.page} title={opened.frameTitle} /> : opened.failure !== undefined ? <p style={{ ...muted, color: 'var(--status-error)' }}>{opened.failure}</p> : null}
            </div>
          ) : null}
        </div>
      )
    }
    case 'knowledge': {
      const knowledge = face.knowledge
      const asked = knowledge.search
      return (
        <div style={{ display: 'flex', flexDirection: 'column', gap: 10 }}>
          <form
            role="search"
            onSubmit={(event) => {
              event.preventDefault()
              void model.search()
            }}
            style={{ display: 'flex', alignItems: 'center', gap: 8 }}
          >
            <label htmlFor="knowledge-search" style={{ fontSize: 'var(--t-small)', color: 'var(--text-secondary)' }}>
              {webWords.searchLabel}
            </label>
            <input ref={search} id="knowledge-search" type="search" value={asked.query} placeholder={webWords.searchHint} aria-keyshortcuts="/" onChange={(event) => model.setQuery(event.target.value)} style={{ flex: '1 1 auto', height: 'var(--control-button)', padding: '0 10px', border: '1px solid var(--line-strong)', borderRadius: 'var(--radius-control)', background: 'var(--surface-control)', color: 'var(--text-primary)', fontSize: 'var(--t-small)' }} />
            <button type="submit" className="btn">
              {webWords.searchButton}
            </button>
          </form>
          {asked.asked !== undefined ? (
            <div>
              <div style={meta}>
                Best first for “{asked.asked}”{asked.retriever === undefined ? '' : ` · ${asked.retriever}`}
              </div>
              {asked.failure !== undefined ? <p style={{ ...muted, color: 'var(--status-error)' }}>{asked.failure}</p> : null}
              {asked.none !== undefined ? <p style={muted}>{asked.none}</p> : null}
              {asked.results.map((result) => (
                <div key={result.decision} style={row}>
                  <span className="mono" style={{ flex: '0 0 56px', fontFamily: 'var(--font-mono)', ...meta }}>
                    {result.score}
                  </span>
                  <span style={{ fontSize: 'var(--t-small)' }}>
                    {result.decision} <span style={{ color: 'var(--text-secondary)' }}>{result.intent}</span>
                  </span>
                </div>
              ))}
            </div>
          ) : null}
          {knowledge.empty !== undefined ? <p style={muted}>{knowledge.empty}</p> : null}
          {knowledge.rows.length > 0 ? (
            <div>
              <div style={meta}>Newest records</div>
              {knowledge.rows.map((record) => (
                <div key={record.id} style={row}>
                  <span style={{ flex: '1 1 auto', fontSize: 'var(--t-small)' }}>
                    {record.decision} <span style={{ color: 'var(--text-secondary)' }}>{record.intent}</span>
                  </span>
                  <span style={meta}>
                    {record.status} · {record.when}
                  </span>
                </div>
              ))}
            </div>
          ) : null}
          {knowledge.more !== undefined ? <p style={muted}>{knowledge.more}</p> : null}
        </div>
      )
    }
  }
}

/** The live view: the stages and their states, the latest iteration, and the loss chart -- or, polled, the stages alone and why. */
function Live({ face }: { readonly face: WebPageFace['training'] }) {
  const live = face.live
  if (!live) return null
  return (
    <div aria-live="polite" style={{ padding: 14, border: '1px solid var(--line-border)', borderRadius: 'var(--radius-card)', background: 'var(--surface-card)', display: 'flex', flexDirection: 'column', gap: 8 }}>
      <div style={{ display: 'flex', alignItems: 'baseline', gap: 10 }}>
        <span style={{ fontWeight: 600, fontSize: 'var(--t-small)' }}>Live: {live.pipeline}</span>
        <span style={meta}>{live.source === 'following' ? 'from its stream' : 'from train status, every 5 s'}</span>
      </div>
      <ol style={{ margin: 0, paddingLeft: 18, display: 'flex', gap: 18, fontSize: 'var(--t-small)' }}>
        {live.stages.map((stage) => (
          <li key={stage.label} style={{ color: stage.state === 'passed' ? 'var(--text-primary)' : stage.state === 'pending' ? 'var(--text-tertiary)' : 'var(--status-accent)' }}>
            {stage.label} · {stage.state}
          </li>
        ))}
      </ol>
      {live.latest !== undefined ? (
        <p className="mono" style={{ ...muted, fontFamily: 'var(--font-mono)' }}>
          {live.latest}
        </p>
      ) : null}
      {live.source === 'following' ? <LossChart points={live.points} iterations={live.iterations} /> : null}
      {live.note !== undefined ? <p style={muted}>{live.note}</p> : null}
    </div>
  )
}
