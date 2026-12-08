// Promote and Roll back on the page (the mod's 3c), as the pane offers them
// (src/business/pane/pane.ts) and design 2a draws them (ConfirmPlan.ts,
// WebPageViewModel.ts): who is offered what; the confirmation, whose command
// is the server's answer to `POST /api/plan/<action>`, shown verbatim (the
// page never builds one); Run it, `POST /api/run/<plan>`, the one way it
// runs; the job watched through `/api/jobs` until it ends; then the outcome
// as the CLI wrote it, and the ledger, models and training read again, the
// active version said from the re-read ledger. One action at a time.
//
// No DOM and no timer of its own: the server, the wait and what reads again
// are handed in (app.js and page.js hand the real ones), so node tests it.
import { UNCONFIGURED } from './documents/models.js'

/** What a running action is called, the pane's and the Jobs section's words. */
export const DOING = { promote: 'Promoting', rollback: 'Rolling back' }
/** Each action's name in an outcome's title. */
const NAMED = { promote: 'Promote', rollback: 'Roll back' }
/** Each action's name once done. */
const DONE = { promote: 'Promoted', rollback: 'Rolled back' }
/** The buttons' words (design 2a). */
export const LABELS = { promote: 'Promote…', rollback: 'Roll back…' }
/** How often a running action's job is looked at. */
export const JOB_POLL_MS = 1_000

/** The backends a run may be promoted into: `models list`'s configured `llamacpp` and `mlx` entries, each once. */
export function promoteTargets(models) {
  const rows = models?.rows ?? []
  return [...new Set(rows.filter((row) => row.backend !== UNCONFIGURED && (row.backendType === 'llamacpp' || row.backendType === 'mlx')).map((row) => row.backend))]
}

/** Promote is offered on a run that ran to its end and whose gate did not fail (the CLI's gate decides the rest). */
export function isPromotable(run) {
  return run.status === 'complete' && run.evalPassed !== false
}

/** The version Roll back returns to: the newest kept version below the active one, or undefined (not offered). */
export function rollbackTarget(ledger) {
  const active = ledger?.active
  if (typeof active !== 'number') return undefined
  const below = (ledger.versions ?? []).filter((version) => typeof version.version === 'number' && version.version < active && !version.pruned).map((version) => version.version)
  return below.length === 0 ? undefined : Math.max(...below)
}

/** What the dialog says the command does, before the command (design 2a's ConfirmPlan). */
export function confirmWords(kind, { run, backend, active, below }) {
  if (kind === 'promote') {
    return {
      title: `Promote ${run} to ${backend}?`,
      does: `Makes run ${run}'s weights ${backend}'s next version, and ${backend} serves it from its next turn. The version active now stays on disk; Roll back returns to it.`,
    }
  }
  return {
    title: `Roll back ${backend} to v${below}?`,
    does: `Makes v${below} ${backend}'s active version again, in place of v${active}. Nothing is deleted: v${active} stays on disk and can be promoted again.`,
  }
}

/** Text's lines as written, its trailing empty ones dropped. */
function linesOf(text) {
  const lines = (typeof text === 'string' ? text : '').replace(/\s+$/, '').split('\n')
  return lines.length === 1 && lines[0] === '' ? [] : lines
}

/** The CLI's 65d document, when stdout is one: `{backend, version, previous}` summed up. */
function documentLine(kind, stdout) {
  let document
  try {
    document = JSON.parse(stdout)
  } catch {
    return undefined
  }
  if (document === null || typeof document !== 'object' || document.object !== `train.${kind}` || typeof document.backend !== 'string' || typeof document.version !== 'number') return undefined
  const was = typeof document.previous === 'number' ? `was v${document.previous}` : 'a new backend'
  return `${document.backend}: v${document.version}, ${was}${kind === 'rollback' ? '; nothing was deleted' : ''}`
}

function exitWords(code) {
  return code < 0 ? `ended by signal ${-code}` : `exited with status ${code}`
}

/** How an ended job went, in the CLI's words: `{tone: 'ok' | 'failed', title, lines}`. */
export function outcomeWords(kind, job) {
  const code = job.exit_code
  if (typeof code !== 'number') return { tone: 'failed', title: `${NAMED[kind]} could not start.`, lines: linesOf(job.stderr) }
  if (code === 0) {
    const summary = documentLine(kind, job.stdout ?? '')
    return { tone: 'ok', title: `${DONE[kind]} (exit 0).`, lines: summary === undefined ? linesOf(job.stdout) : [summary] }
  }
  const stderr = linesOf(job.stderr)
  return { tone: 'failed', title: `${NAMED[kind]} failed (${exitWords(code)}).`, lines: stderr.length > 0 ? stderr : linesOf(job.stdout) }
}

/** The line the re-read ledger gives the outcome: the backend's active version as the ledger now says it. */
function ledgerLine(ledgers, backend) {
  if (!Array.isArray(ledgers)) return undefined
  const ledger = ledgers.find((one) => one.backend === backend)
  if (ledger === undefined) return `The ledger lists no version of ${backend}.`
  return typeof ledger.active === 'number' ? `The ledger now says ${backend}’s active version is v${ledger.active}.` : `The ledger lists no active version of ${backend}.`
}

/** The answer's error, or what the status says. */
function errorOf(answer) {
  if (answer.error !== undefined) return `the page could not reach its server: ${answer.error}`
  return answer.body?.error ?? `the server answered ${answer.status}`
}

export class Actions {
  /**
   * `plan(action, params)`, `run(plan)` and `jobs()` answer as api.js does;
   * `sleep(ms)` waits; `onEnded()` reads the ledger, models and training again
   * and answers the re-read ledgers (or undefined); `changed()` after each change.
   */
  constructor({ plan, run, jobs, sleep, onEnded, changed }) {
    this.server = { plan, run, jobs }
    this.sleep = sleep
    this.onEnded = onEnded
    this.changed = changed
    this.state = { confirm: undefined, running: undefined, outcome: undefined, others: [] }
  }

  set(patch) {
    this.state = { ...this.state, ...patch }
    this.changed()
  }

  /** The server's jobs as last read: another tab's running action makes this page busy too. */
  seeJobs(listing) {
    const mine = this.state.running?.job
    const others = (listing?.jobs ?? []).filter((job) => job.state === 'running' && job.id !== mine && DOING[job.name] !== undefined)
    this.state = { ...this.state, others: others.map((job) => ({ kind: job.name, what: DOING[job.name], command: job.command })) }
  }

  /** The action running now, this page's or another tab's: `{kind, what, command}`, or undefined. */
  busy() {
    const running = this.state.running
    if (running !== undefined) return { kind: running.kind, what: DOING[running.kind], command: running.command }
    return this.state.others[0]
  }

  /** A press while one runs: refused, saying which. Answers whether it was. */
  refuseIfBusy() {
    const busy = this.busy()
    if (busy === undefined) return false
    this.set({ outcome: { tone: 'refused', title: `One action at a time: ${busy.what} is running.`, lines: [busy.command] } })
    return true
  }

  async askPromote(run, targets) {
    if (this.refuseIfBusy() || targets.length === 0) return
    await this.ask('promote', { run, backend: targets[0], options: targets })
  }

  async choose(backend) {
    const confirm = this.state.confirm
    if (confirm?.kind !== 'promote' || !confirm.options.includes(backend)) return
    await this.ask('promote', { ...confirm.given, backend })
  }

  async askRollback(backend, active, below) {
    if (this.refuseIfBusy() || below === undefined) return
    await this.ask('rollback', { backend, active, below })
  }

  /** The dialog, opened while the server plans the command; its command is the server's answer, verbatim. */
  async ask(kind, given) {
    const words = confirmWords(kind, given)
    const shown = { kind, given, backend: given.backend, options: given.options, ...words, command: undefined, plan: undefined, failure: undefined }
    this.set({ confirm: shown, outcome: undefined })
    const params = kind === 'promote' ? { run: given.run, backend: given.backend } : { backend: given.backend }
    let answer
    try {
      answer = await this.server.plan(kind, params)
    } catch (error) {
      answer = { error: error instanceof Error ? error.message : String(error) }
    }
    // A newer ask or a Cancel since: this answer is no longer the dialog's.
    if (this.state.confirm !== shown) return
    if (answer.status === 200 && typeof answer.body?.plan === 'string' && typeof answer.body?.command === 'string') {
      this.set({ confirm: { ...shown, command: answer.body.command, plan: answer.body.plan } })
    } else {
      this.set({ confirm: { ...shown, failure: errorOf(answer) } })
    }
  }

  /** Cancel, Escape, or the dialog closed: nothing runs (the plan expires unused). */
  cancel() {
    if (this.state.confirm !== undefined) this.set({ confirm: undefined })
  }

  dismiss() {
    if (this.state.outcome !== undefined) this.set({ outcome: undefined })
  }

  /** Run it: the plan run once, its job watched to its end, the outcome said, everything read again. */
  async runIt() {
    const confirm = this.state.confirm
    if (confirm?.plan === undefined) return
    this.set({ confirm: undefined })
    if (this.refuseIfBusy()) return
    let answer
    try {
      answer = await this.server.run(confirm.plan)
    } catch (error) {
      answer = { error: error instanceof Error ? error.message : String(error) }
    }
    if (answer.status !== 200 || typeof answer.body?.job !== 'string') {
      this.set({ outcome: { tone: 'failed', title: `${NAMED[confirm.kind]} was not run.`, lines: [errorOf(answer)] } })
      return
    }
    const job = answer.body.job
    this.set({ running: { job, kind: confirm.kind, command: confirm.command, backend: confirm.backend } })
    const ended = await this.waitFor(job)
    const outcome = outcomeWords(confirm.kind, ended)
    this.set({ running: undefined, outcome })
    const ledgers = await this.onEnded()
    const line = ledgerLine(ledgers, confirm.backend)
    if (line !== undefined && this.state.outcome === outcome) this.set({ outcome: { ...outcome, lines: [...outcome.lines, line] } })
  }

  /** The job as `/api/jobs` lists it once it has ended, looked at every JOB_POLL_MS. */
  async waitFor(id) {
    for (;;) {
      await this.sleep(JOB_POLL_MS)
      let answer
      try {
        answer = await this.server.jobs()
      } catch {
        continue
      }
      const job = (answer.body?.jobs ?? []).find((one) => one.id === id)
      if (job?.state === 'ended') return job
    }
  }
}
