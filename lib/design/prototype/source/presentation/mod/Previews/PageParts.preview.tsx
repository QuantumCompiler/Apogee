import { ConfirmDialog } from '../Views/ConfirmDialog'
import { EmbeddedGraph } from '../Views/EmbeddedGraph'
import { LedgerTimeline } from '../Views/LedgerTimeline'
import { LossChart } from '../Views/LossChart'
import { useModPreview } from './ModPreview'
import { graphPage } from './ModWorlds'

/** The page's parts on their own (design 2a): the dialog, the chart, the timeline and the embedded graph, each over its world's face. */
function Surface({ route, children }: { readonly route: string; readonly children: (preview: ReturnType<typeof useModPreview>) => React.ReactNode }) {
  const preview = useModPreview(route)
  return (
    <div className="ap" data-theme={preview.theme.theme} style={{ ...preview.theme.style, position: 'relative', width: 720, minHeight: 320, padding: 20, background: 'var(--surface-window)', color: 'var(--text-primary)', fontFamily: 'var(--font-ui)' }}>
      {children(preview)}
    </div>
  )
}

/** The dialog for Promote. */
export const Dialog = () => <Surface route="web:confirm-promote">{({ page }) => (page.face().confirm ? <ConfirmDialog face={page.face().confirm!} /> : null)}</Surface>

/** The loss chart, the stream thirty lines in. */
export const Chart = () => <Surface route="web:training-live">{({ page }) => <LossChart points={page.chartPoints} iterations={page.face().training.live?.iterations} />}</Surface>

/** The ledger timeline with pruned versions. */
export const Timeline = () => <Surface route="web:ledger">{({ page }) => (page.face().ledger.ledgers[0] ? <LedgerTimeline ledger={page.face().ledger.ledgers[0]!} /> : null)}</Surface>

/** The CLI's graph page in its sandboxed frame. */
export const Embedded = () => <Surface route="web:graph">{() => <EmbeddedGraph page={graphPage} title="The graph ingest, as apogee exports it" height={300} />}</Surface>
