import { CommandOutcome } from '../../../business/reads/CommandRunning'
import type { CommandRunning } from '../../../business/reads/CommandRunning'
import { GraphListEntry, GraphReport, GraphStats } from '../../../business/reads/Graph'
import type { GraphListEntry as GraphEntry } from '../../../business/reads/Graph'
import { KnowledgeQuery, KnowledgeRecord } from '../../../business/reads/Knowledge'
import type { KnowledgeQuery as Query } from '../../../business/reads/Knowledge'
import { ModelRow, RoleEntry } from '../../../business/reads/Models'
import { ReadOutcome } from '../../../business/reads/ReadRunner'
import { TrainingStatus, VersionLedger } from '../../../business/reads/Training'
import { VersionLine, refusedWordsExits } from '../../../business/reads/Version'
import { JobProgress } from '../../../business/jobs/JobProgress'
import type { JobRunning, JobStarting } from '../../../business/jobs/SupervisedJob'
import { JSONValue } from '../../../data/protocol/JSONValue'
import type { ReadDocument } from '../../../data/protocol/ReadDocument'
import { Observable } from '../../styles/Observation/Observable'
import { newestRecords, since, trainingPollMilliseconds, webReadArgs, webSections, webWords } from '../Models/WebWords'
import type { WebRead, WebSection } from '../Models/WebWords'
import { ConfirmPlan } from './ConfirmPlan'

/** What the page needs of the clock: the preset's now, the ticks since, and each tick. */
export interface WebClock {
  readonly now: Date
  readonly ticks: number
  onTick(listener: (tick: number) => void): () => void
}

/** Milliseconds a tick stands for (the stand-in's clock). */
const tickMilliseconds = 400

/** The poll's period in ticks: 5 s, rounded up to whole ticks. */
export const pollTicks = Math.ceil(trainingPollMilliseconds / tickMilliseconds)

/**
 * One read's state, as the mod's pane keeps it: the last good document and
 * when it was read, the latest attempt's failure in the CLI's words, or the
 * binary too old for the word.
 */
interface Read<T> {
  readonly good?: { readonly value: T; readonly at: number }
  readonly failure?: string
  readonly older?: boolean
  /** What the CLI said on a failure whose exit is a fallback's, word for word (an empty store before 65a). */
  readonly said?: string
}

/** An age, as the mod's `ageText` says it: `40 s`, `1 min`, `2 h`. */
export function ageText(milliseconds: number): string {
  const seconds = Math.round(milliseconds / 1000)
  if (seconds < 60) return `${seconds} s`
  const minutes = Math.round(seconds / 60)
  return minutes < 60 ? `${minutes} min` : `${Math.round(minutes / 60)} h`
}

/** A time the CLI printed (UTC), as the page says it: `2026-12-08 05:59`. */
export function stamp(iso: string): string {
  return /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}/.test(iso) ? `${iso.slice(0, 10)} ${iso.slice(11, 16)}` : iso
}

const plural = (count: number, one: string, many = `${one}s`): string => `${count} ${count === 1 ? one : many}`

/** A role as `models status` states it: its `roles` (65b), or before them its `fields` as display text. */
interface Roles {
  readonly roles: readonly RoleEntry[] | undefined
  readonly fields: ReadonlyArray<{ readonly field: string; readonly value: string }>
}

interface Records {
  readonly records: readonly KnowledgeRecord[]
  readonly db: string
}

/** A point of the live chart: an `iteration` event the stream sent, nothing between. */
export interface LossPoint {
  readonly stage: number
  readonly iteration: number
  readonly loss: number
}

/** A section's common state: being read, shown (with the stale lead when a later read failed), failed, or the binary too old. */
export type SectionState =
  | { readonly case: 'reading'; readonly words: string }
  | { readonly case: 'shown'; readonly stale?: string }
  | { readonly case: 'failed'; readonly words: string }
  | { readonly case: 'older'; readonly words: string; readonly update: string }

export interface ActFace {
  readonly label: string
  readonly run: () => void
}

export interface LiveFace {
  readonly pipeline: string
  /** `following` from the stream, or `polled` from `train status` while the binary cannot attach. */
  readonly source: 'following' | 'polled'
  readonly stages: ReadonlyArray<{ readonly label: string; readonly state: string }>
  readonly points: readonly LossPoint[]
  /** Each stage's iterations, as the stream said them. */
  readonly iterations: number | undefined
  /** The newest iteration's numbers, as the stream sent them. */
  readonly latest: string | undefined
  readonly note: string | undefined
}

export interface ConfirmFace {
  readonly plan: ConfirmPlan
  /** Promote's backend pick: the configured llamacpp and mlx backends. */
  readonly pick: { readonly label: string; readonly options: readonly string[]; readonly chosen: string; readonly choose: (backend: string) => void } | undefined
  readonly run: () => void
  readonly cancel: () => void
}

export interface WebPageFace {
  readonly tab: { readonly title: string; readonly address: string }
  readonly header: { readonly title: string; readonly version: string; readonly build: string; readonly reading: boolean; readonly readAgain: ActFace; readonly keys: string }
  readonly sections: ReadonlyArray<{ readonly section: WebSection; readonly title: string; readonly key: string; readonly read: string | undefined; readonly state: SectionState }>
  readonly jobs: { readonly rows: ReadonlyArray<{ readonly what: string; readonly command: string }>; readonly empty: string }
  readonly roles: { readonly lead: string | undefined; readonly rows: ReadonlyArray<{ readonly role: string; readonly backend: string; readonly from: string }> }
  readonly models: { readonly groups: ReadonlyArray<{ readonly title: string; readonly rows: ReadonlyArray<{ readonly name: string; readonly type: string; readonly model: string; readonly state: string; readonly note: string | undefined }> }>; readonly empty: string | undefined }
  readonly training: {
    readonly summary: string
    readonly pipeline: string | undefined
    readonly cycle: string
    readonly recent: ReadonlyArray<{ readonly id: string; readonly words: string; readonly promote: ActFace | undefined }>
    readonly live: LiveFace | undefined
    readonly empty: string | undefined
  }
  readonly ledger: {
    readonly ledgers: ReadonlyArray<{
      readonly backend: string
      readonly versions: ReadonlyArray<{ readonly version: number; readonly run: string; readonly promoted: string; readonly eval: string; readonly active: boolean; readonly pruned: boolean }>
      readonly rollBack: ActFace | undefined
    }>
    readonly empty: string | undefined
  }
  readonly graphs: {
    readonly rows: ReadonlyArray<{ readonly name: string; readonly words: string; readonly open: ActFace }>
    readonly empty: string | undefined
    readonly opened: { readonly name: string; readonly summary: string; readonly facts: string; readonly hubs: readonly string[]; readonly page: string | undefined; readonly frameTitle: string; readonly failure: string | undefined } | undefined
  }
  readonly knowledge: {
    readonly rows: ReadonlyArray<{ readonly id: string; readonly decision: string; readonly intent: string; readonly status: string; readonly when: string }>
    readonly more: string | undefined
    readonly empty: string | undefined
    readonly search: { readonly query: string; readonly asked: string | undefined; readonly results: ReadonlyArray<{ readonly decision: string; readonly intent: string; readonly score: string }>; readonly retriever: string | undefined; readonly none: string | undefined; readonly failure: string | undefined }
  }
  readonly confirm: ConfirmFace | undefined
  readonly toast: string | undefined
}

/**
 * The mod's browser page (design 2a; mod 3b builds it, 3c its actions and
 * live view, 3e its richer views): one scrolling page of the pane's
 * sections in its order, each over the document the mod's server reads from
 * `apogee` -- the server's own reads, over pipes, as 3a's command table
 * holds them. Read again reads every document again; a failed read keeps
 * the last good one beside the CLI's sentence and its age; an older binary
 * (exit 106 or 109) says which release brings the word it lacks. A pipeline
 * running is followed from its stream (65c's `train pipeline attach`), or,
 * against a binary that refuses that, its `train status` read every 5 s
 * while the page is open. Promote and Roll back are asked first in a
 * dialog showing the exact command, then every document read again. Plain
 * TypeScript: the view draws `face()`.
 */
export class WebPageViewModel extends Observable {
  /** The address the tab shows: the server's root, the launch URL's token already dropped by its redirect. */
  static readonly address = '127.0.0.1:52817/'

  private binary: string | undefined = undefined
  private version: Read<VersionLine> = {}
  private roles: Read<Roles> = {}
  private models: Read<readonly ModelRow[]> = {}
  private trainingRead: Read<TrainingStatus> = {}
  private ledgerRead: Read<readonly VersionLedger[]> = {}
  private graphsRead: Read<readonly GraphEntry[]> = {}
  private knowledgeRead: Read<Records> = {}
  private reading = false

  /** The pipeline followed, its progress folded from the stream, and the chart's points. */
  private following: { readonly id: string; readonly job: JobRunning; readonly progress: JobProgress } | undefined = undefined
  private points: LossPoint[] = []
  private followedID: string | undefined = undefined
  /** The binary refused attach: the poll stands in for the stream. */
  attachRefused = false
  private lastPoll = 0

  private confirmPlan: { readonly plan: ConfirmPlan; readonly options?: readonly string[] } | undefined = undefined
  private running: { readonly what: string; readonly command: string } | undefined = undefined
  toast: string | undefined = undefined

  private openedGraph: { readonly name: string; readonly report?: GraphReport | undefined; readonly stats?: GraphStats | undefined; readonly page?: string | undefined; readonly failure?: string | undefined } | undefined = undefined
  query = ''
  private asked: { readonly question: string; readonly answer?: Query | undefined; readonly failure?: string | undefined } | undefined = undefined

  constructor(
    private readonly runner: CommandRunning,
    private readonly starter: JobStarting,
    private readonly clock: WebClock,
  ) {
    super()
    // While a pipeline runs and nothing follows its stream, read train status again every 5 s.
    clock.onTick((tick) => {
      if (!this.polling || tick - this.lastPoll < pollTicks) return
      this.lastPoll = tick
      void this.readTraining()
    })
  }

  connect(binary: string | undefined): void {
    this.binary = binary
  }

  private get time(): number {
    return this.clock.now.getTime() + this.clock.ticks * tickMilliseconds
  }

  /** Whether the poll runs: a pipeline active, and no stream followed. */
  get polling(): boolean {
    return this.trainingRead.good?.value.activePipeline !== undefined && this.following === undefined && this.attachRefused
  }

  // MARK: - Reads

  /** Every document, in the page's order: what opening the page and Read again do. */
  async readAll(): Promise<void> {
    this.reading = true
    this.changed()
    this.version = await this.readVersion()
    this.roles = await this.read(this.roles, 'roles', (document) => ({ roles: RoleEntry.list(document), fields: fieldsOf(document) }))
    this.models = await this.read(this.models, 'models', (document) => ModelRow.list(document))
    await this.readTraining()
    this.ledgerRead = await this.read(this.ledgerRead, 'ledger', (document) => VersionLedger.list(document))
    this.graphsRead = await this.read(this.graphsRead, 'graphs', (document) => GraphListEntry.list(document))
    this.knowledgeRead = await this.read(this.knowledgeRead, 'knowledge', (document) => ({ records: KnowledgeRecord.list(document), db: JSONValue.string(document.value.db) ?? 'knowledge' }))
    this.reading = false
    this.changed()
  }

  /** Read again (`r`). */
  readAgain(): Promise<void> {
    return this.readAll()
  }

  private async readTraining(): Promise<void> {
    this.trainingRead = await this.read(this.trainingRead, 'training', (document) => new TrainingStatus(document))
    this.changed()
    const active = this.trainingRead.good?.value.activePipeline
    if (active !== undefined && this.following === undefined && !this.attachRefused && this.followedID !== active) this.follow(active)
  }

  private async readVersion(): Promise<Read<VersionLine>> {
    if (this.binary === undefined) return { failure: 'apogee is not installed' }
    const outcome = await this.runner.command(this.binary, webReadArgs.version)
    if (outcome.case !== 'done') return { ...this.version, failure: CommandOutcome.failure(outcome) ?? '' }
    const line = VersionLine.of(outcome.stdout)
    return line ? { good: { value: line, at: this.time } } : { ...this.version, failure: 'apogee version printed a line this page does not read' }
  }

  private async read<T>(previous: Read<T>, read: WebRead, decode: (document: ReadDocument) => T): Promise<Read<T>> {
    if (this.binary === undefined) return { failure: 'apogee is not installed' }
    const result = await this.runner.readKeepingStderr(this.binary, webReadArgs[read])
    const outcome = result.outcome
    if (outcome.case === 'document') {
      try {
        return { good: { value: decode(outcome.document), at: this.time } }
      } catch {
        return { ...previous, failure: 'apogee printed a document this page does not read' }
      }
    }
    if (outcome.case === 'failed' && outcome.exit.reason === 'exited' && refusedWordsExits.includes(outcome.exit.status)) return { older: true }
    // Before 65a an empty store exits 1 with a sentence: the empty state, in the CLI's words.
    if (read === 'knowledge' && outcome.case === 'failed' && /no knowledge collection named/.test(result.stderrTail.text)) return { said: result.stderrTail.lastLine ?? '' }
    return { ...(previous.good ? { good: previous.good } : {}), failure: ReadOutcome.failure(outcome) ?? '' }
  }

  // MARK: - Live training

  /** Follows the active pipeline from its stream: `train pipeline attach <id> --output-format stream-json` (65c). */
  private follow(id: string): void {
    const binary = this.binary
    if (binary === undefined) return
    this.followedID = id
    const progress = new JobProgress()
    const job = this.starter.startJob(binary, ['train', 'pipeline', 'attach', id, '--output-format', 'stream-json'], true)
    this.following = { id, job, progress }
    this.points = []
    this.changed()
    void this.watch(id, job, progress)
  }

  private async watch(id: string, job: JobRunning, progress: JobProgress): Promise<void> {
    let refused = false
    for await (const update of job.updates) {
      progress.apply(update)
      if (update.case === 'event' && update.event.case === 'iteration' && update.event.loss !== undefined) {
        this.points.push({ stage: update.event.stage ?? 1, iteration: update.event.iteration, loss: update.event.loss })
      }
      if (update.case === 'ended' && update.end.exit?.reason === 'exited' && refusedWordsExits.includes(update.end.exit.status)) refused = true
      this.changed()
    }
    if (this.following?.id === id) this.following = refused ? undefined : { id, job, progress }
    if (refused) {
      // The binary is older than attach: the poll stands in, from now.
      this.attachRefused = true
      this.lastPoll = this.clock.ticks
      this.changed()
      return
    }
    // Its end: training and the ledger read again.
    await this.readTraining()
    this.ledgerRead = await this.read(this.ledgerRead, 'ledger', (document) => VersionLedger.list(document))
    this.changed()
  }

  /** The chart's points so far: one per `iteration` the stream sent. */
  get chartPoints(): readonly LossPoint[] {
    return this.points
  }

  // MARK: - Acts

  /** The backends Promote may target: configured llamacpp and mlx entries, as the pane picks them. */
  get promoteTargets(): string[] {
    const rows = this.models.good?.value ?? []
    return [...new Set(rows.filter((row) => (row.backendType === 'llamacpp' || row.backendType === 'mlx') && row.backend !== ModelRow.unconfigured).map((row) => row.backend))]
  }

  askPromote(run: string): void {
    const options = this.promoteTargets
    const backend = options[0]
    if (backend === undefined) return
    this.confirmPlan = { plan: ConfirmPlan.promote(run, backend), options }
    this.changed()
  }

  choose(backend: string): void {
    const current = this.confirmPlan
    if (current?.plan.kind !== 'promote') return
    const run = current.plan.args[2] ?? ''
    this.confirmPlan = { ...current, plan: ConfirmPlan.promote(run, backend) }
    this.changed()
  }

  askRollback(backend: string): void {
    const ledger = this.ledgerRead.good?.value.find((each) => each.backend === backend)
    const below = ledger === undefined ? undefined : rollbackTarget(ledger)
    if (ledger?.active === undefined || below === undefined) return
    this.confirmPlan = { plan: ConfirmPlan.rollback(backend, ledger.active, below) }
    this.changed()
  }

  /** Cancel, or Esc. */
  cancel(): void {
    this.confirmPlan = undefined
    this.changed()
  }

  /** Run it: the plan's command, a job of the server's while it runs; its first line the toast; every document read again. */
  async runConfirmed(): Promise<void> {
    const plan = this.confirmPlan?.plan
    this.confirmPlan = undefined
    if (plan === undefined || this.binary === undefined) return
    this.running = { what: plan.kind === 'promote' ? 'Promoting' : 'Rolling back', command: plan.command }
    this.changed()
    const outcome = await this.runner.command(this.binary, plan.args)
    this.running = undefined
    this.toast = outcome.case === 'done' ? (outcome.stdout.split('\n').map((line) => line.trim()).find((line) => line !== '') ?? `${plan.command}: done`) : `${plan.command} failed: ${CommandOutcome.failure(outcome) ?? ''}`
    this.changed()
    await this.readAll()
  }

  dismissToast(): void {
    this.toast = undefined
    this.changed()
  }

  /** A graph opened under its section (3e): its report, its stats and the CLI's own page, in a sandboxed frame. */
  async openGraph(name: string): Promise<void> {
    const binary = this.binary
    if (binary === undefined) return
    this.openedGraph = { name }
    this.changed()
    const report = ReadOutcome.documentOf(await this.runner.read(binary, ['graph', 'report', '--graph', name]))
    const stats = ReadOutcome.documentOf(await this.runner.read(binary, ['graph', 'stats', name]))
    const page = await this.runner.command(binary, ['graph', 'export', 'html', '--graph', name, '-o', '-'])
    this.openedGraph = {
      name,
      report: report === undefined ? undefined : GraphReport.read(report),
      stats: stats === undefined ? undefined : GraphStats.read(stats),
      page: page.case === 'done' ? page.stdout : undefined,
      failure: page.case === 'done' ? undefined : CommandOutcome.failure(page),
    }
    this.changed()
  }

  closeGraph(): void {
    this.openedGraph = undefined
    this.changed()
  }

  setQuery(query: string): void {
    this.query = query
    this.changed()
  }

  /** Search (`/`): `knowledge query --top-k 5 --rerank off -- <question>`, as 3a's row asks it. */
  async search(): Promise<void> {
    const question = this.query.trim()
    if (question === '' || this.binary === undefined) return
    this.asked = { question }
    this.changed()
    const outcome = await this.runner.read(this.binary, ['knowledge', 'query', '--top-k', String(newestRecords), '--rerank', 'off', '--', question])
    const document = ReadOutcome.documentOf(outcome)
    const answer = document === undefined ? undefined : KnowledgeQuery.read(document)
    this.asked = answer ? { question, answer } : { question, failure: ReadOutcome.failure(outcome) ?? 'apogee printed a document this page does not read' }
    this.changed()
  }

  // MARK: - The face

  face(): WebPageFace {
    const version = this.version.good?.value
    const versionWords = version === undefined ? (this.version.failure ?? webWords.reading('apogee version')) : `Apogee ${version.version} · ${version.channel === undefined ? 'its channel not said' : `${version.channel} channel`}`
    return {
      tab: { title: webWords.title, address: WebPageViewModel.address },
      header: { title: webWords.title, version: versionWords, build: version?.build ?? '', reading: this.reading, readAgain: { label: webWords.readAgain, run: () => void this.readAgain() }, keys: 'r' },
      sections: webSections.map((each) => ({ section: each.section, title: each.title, key: each.key, read: each.read === undefined ? undefined : `apogee ${webReadArgs[each.read].join(' ')}`, state: this.stateOf(each.section) })),
      jobs: this.jobsFace(),
      roles: this.rolesFace(),
      models: this.modelsFace(),
      training: this.trainingFace(),
      ledger: this.ledgerFace(),
      graphs: this.graphsFace(),
      knowledge: this.knowledgeFace(),
      confirm: this.confirmFace(),
      toast: this.toast,
    }
  }

  private stateOf(section: WebSection): SectionState {
    const reads: Record<Exclude<WebSection, 'jobs'>, Read<unknown>> = { roles: this.roles, models: this.models, training: this.trainingRead, ledger: this.ledgerRead, graphs: this.graphsRead, knowledge: this.knowledgeRead }
    if (section === 'jobs') return { case: 'shown' }
    const read = reads[section]
    const args = webReadArgs[section]
    if (read.older) {
      const version = this.version.good?.value
      const release = section === 'graphs' ? since.graphs : undefined
      return { case: 'older', words: webWords.older(section === 'graphs' ? 'list graphs' : `read ${section}`, args.join(' '), release, version?.version ?? 'this one'), update: webWords.update(version?.channel) }
    }
    if (read.good) return read.failure === undefined ? { case: 'shown' } : { case: 'shown', stale: `${webWords.staleLead(ageText(this.time - read.good.at))} ${read.failure}` }
    if (read.said !== undefined) return { case: 'shown' }
    if (read.failure !== undefined) return { case: 'failed', words: read.failure }
    return { case: 'reading', words: webWords.reading(`apogee ${args.join(' ')}`) }
  }

  private jobsFace(): WebPageFace['jobs'] {
    const rows: Array<{ what: string; command: string }> = []
    if (this.running) rows.push(this.running)
    if (this.following && this.following.progress.status.case === 'running') rows.push({ what: `Following ${this.following.id}`, command: `apogee train pipeline attach ${this.following.id} --output-format stream-json` })
    return { rows, empty: webWords.noJobs }
  }

  private rolesFace(): WebPageFace['roles'] {
    const value = this.roles.good?.value
    if (!value) return { lead: undefined, rows: [] }
    if (value.roles === undefined) return { lead: webWords.rolesTextual, rows: value.fields.map((field) => ({ role: field.field, backend: field.value, from: '' })) }
    return {
      lead: undefined,
      rows: value.roles.map((role) => ({ role: role.role, backend: role.backend ?? 'not set', from: role.backend === undefined ? (role.helper ? 'runs on the chat’s backend once one is set' : '') : role.from === 'default' ? 'via models.default' : `via ${role.from}` })),
    }
  }

  private modelsFace(): WebPageFace['models'] {
    const rows = this.models.good?.value
    if (!rows) return { groups: [], empty: undefined }
    const row = (each: ModelRow) => ({ name: each.backend === ModelRow.unconfigured ? each.model : each.backend, type: each.backend === ModelRow.unconfigured ? `stored ${each.format ?? each.group}` : each.backendType, model: each.backend === ModelRow.unconfigured ? (each.note ?? '') : each.model, state: each.state, note: each.backend === ModelRow.unconfigured ? undefined : each.note })
    const groups = [
      { title: 'Local', rows: rows.filter((each) => each.section === 'local' && each.group !== 'other').map(row) },
      { title: 'Cloud', rows: rows.filter((each) => each.section === 'cloud').map(row) },
      { title: 'Other', rows: rows.filter((each) => each.section !== 'cloud' && each.group === 'other').map(row) },
    ].filter((group) => group.rows.length > 0)
    return { groups, empty: groups.length === 0 ? webWords.noModels : undefined }
  }

  private trainingFace(): WebPageFace['training'] {
    const status = this.trainingRead.good?.value
    const live = this.liveFace(status)
    if (!status) return { summary: '', pipeline: undefined, cycle: '', recent: [], live, empty: undefined }
    const targets = this.promoteTargets
    const latest = status.latestPipeline
    const cycle = status.cycle
    const nothing = status.runs === 0 && status.pipelines === 0 && cycle === undefined
    return {
      summary: `${plural(status.runs, 'run')} · ${plural(status.pipelines, 'pipeline')} · ${status.runningIDs.length === 0 ? 'nothing training' : `${plural(status.runningIDs.length, 'run')} training`}`,
      pipeline: latest === undefined ? undefined : `Latest pipeline ${latest.id} (${latest.specName}): ${latest.status}, ${latest.passed} of ${plural(latest.stages, 'stage')} passed${latest.completedAt === undefined ? '' : `, finished ${stamp(latest.completedAt)}`}`,
      cycle: cycle === undefined ? webWords.noCycle : `The cycle on ${cycle.backend}: anchor v${cycle.anchorVersion}, ${plural(cycle.totalRuns, 'pass', 'passes')}${cycle.halted ? `, halted: ${cycle.haltReason}` : ''}`,
      recent: status.recent.map((run) => ({
        id: run.id,
        words: `${run.status}${run.method === '' ? '' : ` · ${run.method}`}${run.iterations === undefined ? '' : ` · ${run.iterations} iterations`}${run.finalLoss === undefined ? '' : ` · loss ${run.finalLoss}`}${run.evalPassed === undefined ? '' : run.evalPassed ? ' · gate passed' : ' · gate failed'}${run.finishedAt === '' ? '' : ` · ${stamp(run.finishedAt)}`}`,
        promote: run.status === 'complete' && run.evalPassed !== false && targets.length > 0 ? { label: 'Promote…', run: () => this.askPromote(run.id) } : undefined,
      })),
      live,
      empty: nothing ? webWords.noTraining : undefined,
    }
  }

  private liveFace(status: TrainingStatus | undefined): LiveFace | undefined {
    const followed = this.following
    if (followed) {
      const progress = followed.progress
      const stages = [...progress.stages.entries()].sort(([a], [b]) => a - b).map(([, stage]) => ({ label: stage.label, state: stage.state }))
      const it = progress.iteration
      const latest = it === undefined ? undefined : `stage ${it.stage ?? 1} · iteration ${it.iteration}${it.iterations === undefined ? '' : ` of ${it.iterations}`}${it.loss === undefined ? '' : ` · loss ${it.loss.toFixed(2)}`}${it.lr === undefined ? '' : ` · lr ${it.lr}`}${it.throughput === undefined ? '' : ` · ${it.throughput} it/s`}`
      const ended = progress.status.case === 'done' ? 'The pipeline finished: training and the ledger read again.' : progress.status.case === 'failed' ? `The stream ended: ${progress.status.message}` : undefined
      return { pipeline: followed.id, source: 'following', stages, points: [...this.points], iterations: it?.iterations, latest, note: ended ?? (this.points.length === 0 ? webWords.liveWaiting : undefined) }
    }
    const active = status?.activePipeline
    if (active === undefined || !this.attachRefused) return undefined
    const latest = status?.latestPipeline
    const stages = latest === undefined ? [] : Array.from({ length: latest.stages }, (_, index) => ({ label: `stage ${index + 1}`, state: index < latest.passed ? 'passed' : status?.runningIDs.some((id) => id.endsWith(`-s${index}`)) ? 'training' : 'pending' }))
    return { pipeline: active, source: 'polled', stages, points: [], iterations: undefined, latest: undefined, note: webWords.liveOlder }
  }

  private ledgerFace(): WebPageFace['ledger'] {
    const ledgers = this.ledgerRead.good?.value
    if (!ledgers) return { ledgers: [], empty: undefined }
    return {
      ledgers: ledgers.map((ledger) => ({
        backend: ledger.backend,
        versions: ledger.versions.map((version) => ({
          version: version.version,
          run: version.runID,
          promoted: stamp(version.promotedAt),
          eval: version.evalScore === undefined ? 'not gated' : `${Math.round(version.evalScore * 100)}%${version.evalPassed === false ? ', failed' : ''}`,
          active: version.version === ledger.active,
          pruned: version.pruned,
        })),
        rollBack: rollbackTarget(ledger) === undefined ? undefined : { label: 'Roll back…', run: () => this.askRollback(ledger.backend) },
      })),
      empty: ledgers.length === 0 ? webWords.noLedger : undefined,
    }
  }

  private graphsFace(): WebPageFace['graphs'] {
    const graphs = this.graphsRead.good?.value ?? []
    const opened = this.openedGraph
    return {
      rows: graphs.map((graph) => ({
        name: graph.name,
        words: `${graph.kind === 'collection' ? 'a collection’s graph' : 'named'} · ${plural(graph.nodes, 'entity', 'entities')} · ${plural(graph.edges, 'relation')}${graph.lastBuild === '' ? ' · never built' : ` · built ${stamp(graph.lastBuild)}`}${graph.sources.length === 0 ? '' : ` · ${graph.sources.join(', ')}`}`,
        open: { label: 'Open', run: () => void this.openGraph(graph.name) },
      })),
      empty: this.graphsRead.good && graphs.length === 0 ? webWords.noGraphs : undefined,
      opened:
        opened === undefined
          ? undefined
          : {
              name: opened.name,
              summary: opened.report?.summary ?? webWords.reading(`apogee graph report --graph ${opened.name}`),
              facts: opened.stats === undefined ? '' : `${plural(opened.stats.nodes, 'entity', 'entities')} · ${plural(opened.stats.edges, 'relation')} · ${plural(opened.stats.codeFiles, 'code file')} · ${plural(opened.stats.communities, 'community', 'communities')} · ${opened.stats.staleFiles === 0 ? 'nothing stale' : `${plural(opened.stats.staleFiles, 'stale file')}`}`,
              hubs: (opened.report?.hubs ?? []).slice(0, 5).map((hub) => `${hub.node.name} (${hub.node.type}) · ${plural(hub.degree, 'relation')}`),
              page: opened.page,
              frameTitle: webWords.graphFrameTitle(opened.name),
              failure: opened.failure,
            },
    }
  }

  private knowledgeFace(): WebPageFace['knowledge'] {
    const value = this.knowledgeRead.good?.value
    const records = value?.records ?? []
    const asked = this.asked
    return {
      rows: records.slice(0, newestRecords).map((record) => ({ id: record.id, decision: record.decision, intent: record.intent, status: record.status, when: stamp(record.timestamp) })),
      more: records.length > newestRecords ? webWords.moreRecords(records.length - newestRecords, value?.db ?? 'knowledge') : undefined,
      empty: this.knowledgeRead.said ?? (value && records.length === 0 ? webWords.noRecords : undefined),
      search: {
        query: this.query,
        asked: asked?.question,
        results: (asked?.answer?.matches ?? []).map((match) => ({ decision: match.record.decision, intent: match.record.intent, score: KnowledgeQuery.score(match) })),
        retriever: asked?.answer === undefined ? undefined : `${asked.answer.retriever} retriever${asked.answer.reranked ? ', reranked' : ''}`,
        none: asked?.answer && asked.answer.matches.length === 0 ? webWords.noMatch : undefined,
        failure: asked?.failure,
      },
    }
  }

  private confirmFace(): ConfirmFace | undefined {
    const current = this.confirmPlan
    if (!current) return undefined
    const options = current.options
    return {
      plan: current.plan,
      pick: options === undefined ? undefined : { label: 'Promote to', options, chosen: current.plan.args[4] ?? '', choose: (backend) => this.choose(backend) },
      run: () => void this.runConfirmed(),
      cancel: () => this.cancel(),
    }
  }
}

/** The version Roll back returns to: the newest kept version below the active one. */
export function rollbackTarget(ledger: VersionLedger): number | undefined {
  const active = ledger.active
  if (active === undefined) return undefined
  const below = ledger.versions.filter((version) => version.version < active && !version.pruned).map((version) => version.version)
  return below.length === 0 ? undefined : Math.max(...below)
}

/** `models status`' `fields`, each role's display text. */
function fieldsOf(document: ReadDocument): Array<{ field: string; value: string }> {
  return (JSONValue.array(document.value.fields) ?? []).flatMap((entry) => {
    const row = JSONValue.object(entry)
    const field = JSONValue.string(row?.field)
    return field === undefined ? [] : [{ field, value: JSONValue.string(row?.value) ?? '' }]
  })
}
