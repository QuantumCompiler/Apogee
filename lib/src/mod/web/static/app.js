// The browser page (the mod's 3b), wired: the loop (page.js) over the
// server (api.js) and the real clock, drawn (draw/page.js) after every
// change. Opening reads everything; Read again (its button, or r) reads it
// all again; the training read repeats every 15 s while the tab is visible
// (every 5 s while a pipeline runs) and never while it is hidden; 1-7 go to
// the sections. Since 3c the server's events (the live view, jobs ending),
// and Promote and Roll back: the dialog (draw/dialog.js) and the outcome.
// Since 3e a graph's Open and Close, and the search (its box, or /).
// No inline script: index.html loads this module alone.
import { events, jobs, plan, read, run } from './api.js'
import { drawDialog, drawOutcome, isDialogOpen } from './draw/dialog.js'
import { drawHeader, drawSections } from './draw/page.js'
import { Page } from './page.js'
import { READ_AGAIN_KEY, SEARCH_KEY, SECTIONS, WORDS } from './words/words.js'

/** How often the poll asks whether the training read is due (page.js decides). */
const TICK_MS = 1_000

const page = new Page({
  read,
  jobs,
  plan,
  run,
  now: () => Date.now(),
  isVisible: () => document.visibilityState === 'visible',
  sleep: (ms) => new Promise((resolve) => setTimeout(resolve, ms)),
})

const elements = {
  title: document.getElementById('title'),
  version: document.getElementById('version'),
  readAgain: document.getElementById('read-again'),
  readAgainLabel: document.getElementById('read-again-label'),
  readAgainKey: document.getElementById('read-again-key'),
  sections: document.getElementById('sections'),
  toast: document.getElementById('toast'),
  overlay: document.getElementById('overlay'),
}

/** The buttons' presses: each asks the server for the command, which the dialog then shows. */
const acts = {
  promote: (runId, targets) => void page.actions.askPromote(runId, targets),
  rollBack: (backend, active, below) => void page.actions.askRollback(backend, active, below),
  openGraph: (name) => void page.openGraph(name),
  closeGraph: () => page.closeGraph(),
  search: (question) => void page.search(question),
}
const dialogActs = {
  cancel: () => page.actions.cancel(),
  run: () => void page.actions.runIt(),
  choose: (backend) => void page.actions.choose(backend),
}

let pending = false
function draw() {
  // One drawing a frame, however many reads ended in it.
  if (pending) return
  pending = true
  requestAnimationFrame(() => {
    pending = false
    const face = page.face()
    drawHeader(elements, face.header)
    drawSections(elements.sections, face, acts)
    drawOutcome(elements.toast, face.outcome, () => page.actions.dismiss(), WORDS.dismiss)
    drawDialog(elements.overlay, face.confirm, dialogActs)
  })
}

page.onChange(draw)
elements.readAgain.addEventListener('click', () => void page.readAll())

window.addEventListener('keydown', (event) => {
  if (event.metaKey || event.ctrlKey || event.altKey || event.repeat) return
  // The dialog's keys are its own (Escape, Tab); the page's wait while it is open.
  if (isDialogOpen()) return
  const target = event.target
  if (target instanceof HTMLElement && (target.isContentEditable || ['INPUT', 'SELECT', 'TEXTAREA'].includes(target.tagName))) return
  if (event.key === READ_AGAIN_KEY) {
    event.preventDefault()
    void page.readAll()
  } else if (event.key === SEARCH_KEY) {
    const search = document.getElementById('knowledge-search')
    if (search === null) return
    event.preventDefault()
    search.focus()
  } else if (SECTIONS.some((section) => section.key === event.key)) {
    event.preventDefault()
    document.querySelector(`[data-section-key="${event.key}"]`)?.scrollIntoView({ block: 'start' })
  }
})

// The poll: a hidden tab reads nothing; one shown again reads what is due at once.
setInterval(() => void page.tick(), TICK_MS)
document.addEventListener('visibilitychange', () => void page.tick())

// The server's events: the training watch runs while this stream is open, and
// the open stream is what keeps the server from its idle stop.
events((name, data) => void page.event(name, data))

draw()
void page.readAll()
