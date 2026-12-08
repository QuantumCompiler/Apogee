import { WebPage } from '../Views/WebPage'
import type { ModPreview } from './ModPreview'
import { useModPreview } from './ModPreview'

/**
 * Apogee's browser page on its own (design 2a), one export per state a
 * person sees differently, each over the stand-in's world and opened by the
 * person's own acts.
 */
const frame = { width: 1080, height: 760, keys: false } as const

function Page({ route, then }: { readonly route: string; readonly then?: (preview: ModPreview) => void | Promise<void> }) {
  const { page, theme } = useModPreview(route, then)
  return <WebPage model={page} theme={theme} frame={frame} />
}

/** At parity on a populated home: every section over its document. */
export const Populated = () => <Page route="web" />

/** A fresh install: each section's empty state. */
export const Fresh = () => <Page route="web:fresh" />

/** A read that failed after a good one: the CLI's sentence beside the last good read and its age. */
export const Stale = () => <Page route="web:stale" />

/** An older binary: what it lacks, naming the release that brings it. */
export const Older = () => <Page route="web:older" />

/** A pipeline followed from its stream: the stages moving, the loss chart growing. */
export const TrainingLive = () => <Page route="web:training-live" />

/** A binary that cannot attach: train status every 5 s, its stages, no chart. */
export const TrainingElsewhere = () => <Page route="web:training-elsewhere" />

/** The ledger: pruned versions dimmed, the active one marked. */
export const Ledger = () => <Page route="web:ledger" />

/** Promote asked: the backend pick and the exact command. */
export const ConfirmPromote = () => <Page route="web:confirm-promote" />

/** Roll back asked: the exact command. */
export const ConfirmRollback = () => <Page route="web:confirm-rollback" />

/** Rolled back: the CLI's first line as the toast, the ledger read again. */
export const RolledBack = () => <Page route="web:rolled-back" />

/** A graph opened: its report, its stats and the CLI's own page in a sandboxed frame. */
export const Graph = () => <Page route="web:graph" />

/** Knowledge searched: the records best first, the retriever that ran. */
export const KnowledgeSearch = () => <Page route="web:knowledge-search" />
