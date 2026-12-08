// The page's loop, as the mod's pane runs its own (src/business/pane/pane.ts):
// every read on open and on Read again, in the page's order, one at a time,
// each waiting for the one before; the training read (with the server's
// jobs) again every 15 s while the tab is visible, none while it is hidden;
// the last good reading of each kept beside a later failure.
//
// No DOM and no timer of its own: the server, the clock and whether the tab
// is visible are handed in (app.js hands the real ones), so node tests it.
import { nextRead, outcomeOf } from './documents/answer.js'
import { pageFace } from './words/sections.js'
import { POLL_MS, READS } from './words/words.js'

export class Page {
  /**
   * `read(name)` and `jobs()` answer as api.js does (`{status, body}` or
   * `{error}`); `now()` is milliseconds; `isVisible()` the tab's visibility.
   */
  constructor({ read, jobs, now, isVisible }) {
    this.server = { read, jobs }
    this.now = now
    this.isVisible = isVisible
    this.state = { reads: {}, jobs: {}, reading: false }
    this.listeners = []
    this.queue = Promise.resolve()
    this.queued = 0
    this.trainingAt = undefined
  }

  /** `listener()` after every change of what the page shows. */
  onChange(listener) {
    this.listeners.push(listener)
  }

  /** What the page shows now. */
  face() {
    return pageFace(this.state, this.now())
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
      this.state = { ...this.state, reading: false }
      this.changed()
    })
  }

  /**
   * The poll: when the tab is visible, nothing is being read, and the last
   * training read began 15 s ago or more, the server's jobs and training are
   * read again. A hidden tab reads nothing.
   */
  tick() {
    if (!this.isVisible() || this.queued > 0) return Promise.resolve()
    if (this.trainingAt !== undefined && this.now() - this.trainingAt < POLL_MS) return Promise.resolve()
    return this.enqueue(async () => {
      await this.readJobs()
      await this.readOne('training')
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
