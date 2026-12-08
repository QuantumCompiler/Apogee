// The page's loop, as the mod's pane runs its own (src/business/pane/pane.ts):
// every read on open and on Read again, in the page's order, one at a time,
// each waiting for the one before; the training read (with the server's
// jobs) again every 15 s while the tab is visible -- every 5 s while a
// pipeline runs (3c) -- none while it is hidden; the last good reading of
// each kept beside a later failure. Since 3c also the server's `training`
// events (the live view; a run's end reads training and the ledger again)
// and Promote and Roll back (actions.js; an action's end reads the ledger,
// models and training again). Since 3e a graph opened (its report, then its
// stats, read by name; Read again reads them again) and knowledge search (the
// knowledge-query row with the question, trimmed; an empty one runs nothing),
// each queued behind the reads like every other.
//
// No DOM and no timer of its own: the server, the clock, the wait and whether
// the tab is visible are handed in (app.js hands the real ones), so node tests it.
import { Actions } from './actions.js'
import { nextRead, outcomeOf } from './documents/answer.js'
import { nextLive } from './live.js'
import { pageFace } from './words/sections.js'
import { LIVE_POLL_MS, POLL_MS, READS } from './words/words.js'

export class Page {
  /**
   * `read(name, params)`, `jobs()`, `plan(action, params)` and `run(plan)` answer as
   * api.js does (`{status, body}` or `{error}`); `now()` is milliseconds;
   * `isVisible()` the tab's visibility; `sleep(ms)` waits.
   */
  constructor({ read, jobs, plan, run, now, isVisible, sleep }) {
    this.server = { read, jobs }
    this.now = now
    this.isVisible = isVisible
    this.state = { reads: {}, jobs: {}, reading: false, live: undefined, graph: undefined, search: undefined }
    this.listeners = []
    this.queue = Promise.resolve()
    this.queued = 0
    this.trainingAt = undefined
    this.actions = new Actions({
      plan: plan ?? (async () => ({ error: 'no server' })),
      run: run ?? (async () => ({ error: 'no server' })),
      jobs: () => this.ask(() => this.server.jobs()),
      sleep: sleep ?? ((ms) => new Promise((resolve) => setTimeout(resolve, ms))),
      onEnded: () => this.readBack(),
      changed: () => this.changed(),
    })
  }

  /** `listener()` after every change of what the page shows. */
  onChange(listener) {
    this.listeners.push(listener)
  }

  /** What the page shows now. */
  face() {
    return pageFace({ ...this.state, actions: { ...this.actions.state, busy: this.actions.busy() } }, this.now())
  }

  /** How often the training read repeats now: every 5 s while a pipeline runs, else every 15 s. */
  pollMs() {
    const live = this.state.live
    const following = live !== undefined && live.ended === undefined
    const active = this.state.reads.training?.good?.value.activePipeline !== undefined
    return following || active ? LIVE_POLL_MS : POLL_MS
  }

  /**
   * One event from the server's /events: `training` folds into the live view
   * (a run's end reads training and the ledger again); a `job`'s end reads
   * the server's jobs again. Answers the reads it started, if any.
   */
  event(name, data) {
    if (name === 'training') {
      const live = nextLive(this.state.live, data)
      if (live === this.state.live) return Promise.resolve()
      this.state = { ...this.state, live }
      this.changed()
      if (data.kind === 'ended') {
        return this.enqueue(async () => {
          await this.readOne('training')
          await this.readOne('ledger')
        })
      }
      return Promise.resolve()
    }
    if (name === 'job' && data?.kind === 'ended') return this.enqueue(() => this.readJobs())
    return Promise.resolve()
  }

  /** After an action: the server's jobs, the ledger, models and training read again; the ledgers answered. */
  readBack() {
    return this.enqueue(async () => {
      await this.readJobs()
      for (const name of ['ledger', 'models', 'training']) await this.readOne(name)
      return this.state.reads.ledger?.good?.value.ledgers
    })
  }

  /** Every read, in the page's order: what opening the page and Read again do. Queued behind any read under way. */
  readAll() {
    return this.enqueue(async () => {
      this.state = { ...this.state, reading: true }
      this.changed()
      for (const name of READS) {
        await this.readOne(name)
        if (name === 'version') await this.readJobs()
      }
      if (this.state.graph !== undefined) await this.readGraph(this.state.graph.name)
      this.state = { ...this.state, reading: false }
      this.changed()
    })
  }

  /**
   * The poll: when the tab is visible, nothing is being read, and the last
   * training read began 15 s ago or more (5 s while a pipeline runs), the
   * server's jobs and training are read again. A hidden tab reads nothing.
   */
  tick() {
    if (!this.isVisible() || this.queued > 0) return Promise.resolve()
    if (this.trainingAt !== undefined && this.now() - this.trainingAt < this.pollMs()) return Promise.resolve()
    return this.enqueue(async () => {
      await this.readJobs()
      await this.readOne('training')
    })
  }

  /** A graph opened (3e): its report, then its stats, read by its name; the frame is the server's /graph/<name>. Opening the one open does nothing. */
  openGraph(name) {
    if (this.state.graph?.name === name) return Promise.resolve()
    this.state = { ...this.state, graph: { name, report: {}, stats: {} } }
    this.changed()
    return this.enqueue(() => this.readGraph(name))
  }

  /** The graph view closed: its frame and readings forgotten. */
  closeGraph() {
    if (this.state.graph === undefined) return
    this.state = { ...this.state, graph: undefined }
    this.changed()
  }

  /** The opened graph's report and stats read again; a reading for a graph no longer open is dropped. */
  async readGraph(name) {
    for (const [key, row] of [
      ['report', 'graph-report'],
      ['stats', 'graph-stats'],
    ]) {
      if (this.state.graph?.name !== name) return
      const answer = await this.ask(() => this.server.read(row, { graph: name }))
      const graph = this.state.graph
      if (graph?.name !== name) return
      this.state = { ...this.state, graph: { ...graph, [key]: nextRead(graph[key], outcomeOf(row, answer), this.now()) } }
      this.changed()
    }
  }

  /**
   * Knowledge searched (3e): the knowledge-query row with `question`, trimmed,
   * after `--` (the server's row). An empty question runs nothing and answers
   * false; else true once the answer is in.
   */
  search(question) {
    const asked = typeof question === 'string' ? question.trim() : ''
    if (asked === '') return Promise.resolve(false)
    this.state = { ...this.state, search: { question: asked, read: {} } }
    this.changed()
    return this.enqueue(async () => {
      const answer = await this.ask(() => this.server.read('knowledge-query', { question: asked }))
      if (this.state.search?.question !== asked) return true
      this.state = { ...this.state, search: { question: asked, read: nextRead(this.state.search.read, outcomeOf('knowledge-query', answer), this.now()) } }
      this.changed()
      return true
    })
  }

  enqueue(work) {
    this.queued += 1
    const run = this.queue.then(work).finally(() => {
      this.queued -= 1
    })
    // A failure of one never stops the ones after it.
    this.queue = run.catch(() => undefined)
    return run
  }

  async readOne(name) {
    if (name === 'training') this.trainingAt = this.now()
    const answer = await this.ask(() => this.server.read(name))
    const reads = { ...this.state.reads, [name]: nextRead(this.state.reads[name] ?? {}, outcomeOf(name, answer), this.now()) }
    this.state = { ...this.state, reads }
    this.changed()
  }

  async readJobs() {
    const answer = await this.ask(() => this.server.jobs())
    this.state = { ...this.state, jobs: nextRead(this.state.jobs, outcomeOf('jobs', answer), this.now()) }
    if (this.state.jobs.good !== undefined) this.actions.seeJobs(this.state.jobs.good.value)
    this.changed()
  }

  /** The server's answer, or why there was none (`{error}`): a read never throws past here. */
  async ask(call) {
    try {
      return await call()
    } catch (error) {
      return { error: error instanceof Error ? error.message : String(error) }
    }
  }

  changed() {
    for (const listener of this.listeners) listener()
  }
}
