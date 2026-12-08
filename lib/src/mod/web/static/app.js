// The browser page (the mod's 3b), wired: the loop (page.js) over the
// server (api.js) and the real clock, drawn (draw/page.js) after every
// change. Opening reads everything; Read again (its button, or r) reads it
// all again; the training read repeats every 15 s while the tab is visible
// and never while it is hidden; 1-7 go to the sections. No inline script:
// index.html loads this module alone.
import { jobs, read } from './api.js'
import { drawHeader, drawSections } from './draw/page.js'
import { Page } from './page.js'
import { READ_AGAIN_KEY, SECTIONS } from './words/words.js'

/** How often the poll asks whether the training read is due (page.js decides). */
const TICK_MS = 1_000

const page = new Page({ read, jobs, now: () => Date.now(), isVisible: () => document.visibilityState === 'visible' })

const elements = {
  title: document.getElementById('title'),
  version: document.getElementById('version'),
  readAgain: document.getElementById('read-again'),
  readAgainLabel: document.getElementById('read-again-label'),
  readAgainKey: document.getElementById('read-again-key'),
  sections: document.getElementById('sections'),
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
    drawSections(elements.sections, face)
  })
}

page.onChange(draw)
elements.readAgain.addEventListener('click', () => void page.readAll())

window.addEventListener('keydown', (event) => {
  if (event.metaKey || event.ctrlKey || event.altKey || event.repeat) return
  const target = event.target
  if (target instanceof HTMLElement && (target.isContentEditable || ['INPUT', 'SELECT', 'TEXTAREA'].includes(target.tagName))) return
  if (event.key === READ_AGAIN_KEY) {
    event.preventDefault()
    void page.readAll()
  } else if (SECTIONS.some((section) => section.key === event.key)) {
    event.preventDefault()
    document.querySelector(`[data-section-key="${event.key}"]`)?.scrollIntoView({ block: 'start' })
  }
})

// The poll: a hidden tab reads nothing; one shown again reads what is due at once.
setInterval(() => void page.tick(), TICK_MS)
document.addEventListener('visibilitychange', () => void page.tick())

draw()
void page.readAll()
