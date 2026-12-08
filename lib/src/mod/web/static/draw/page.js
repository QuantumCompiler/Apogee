// The page drawn from its face (words/sections.js), as design 2a draws it
// (lib/design/prototype/source/presentation/mod/Views/WebPage.tsx): the
// header (the binary's version and channel, Read again on r), then one
// column of the pane's sections in its order, each headed by its title,
// its key and the read it draws, its body after its state. Since 3c the
// Promote and Roll back buttons (handed their presses as `acts`) and the
// live view. Since 3e the richer views: the loss chart in the live view, each
// ledger's timeline, a graph opened in its sandboxed frame beside its report
// and stats, and Knowledge's search. Classes only; the look is styles.css's.
import { graphPage } from '../api.js'
import { lossChart } from '../charts/loss.js'
import { timelineChart } from '../charts/timeline.js'
import { button, h } from './dom.js'
import { svgOf } from './svg.js'

/** The header's words, into the elements index.html holds. */
export function drawHeader(elements, header) {
  elements.title.textContent = header.title
  elements.version.textContent = header.build === '' ? header.version : `${header.version} · ${header.build}`
  elements.readAgainLabel.textContent = header.readAgain
  elements.readAgainKey.textContent = header.keys
  elements.readAgain.setAttribute('aria-busy', header.reading ? 'true' : 'false')
}

/** Each section's element as last drawn, with the face it was drawn from. */
const drawn = new Map()

/**
 * The parts of a section drawn into a slot of their own, so their news
 * leaves the rest of the section standing: the live view (3c), the opened
 * graph's report and stats -- its frame stays, and is not loaded again -- and
 * the search's answer, the box keeping what is typed in it (3e). `pick` is
 * the part, `without` the section's face with the part reduced to what the
 * section itself draws.
 */
const SLOTS = {
  training: {
    selector: '.live-slot',
    pick: (section) => section.body?.live,
    without: (section) => ({ ...section, body: { ...section.body, live: section.body.live !== undefined } }),
    draw: (live) => drawLive(live),
  },
  graphs: {
    selector: '.graph-report-slot',
    pick: (section) => section.body?.opened?.report,
    without: (section) => ({ ...section, body: { ...section.body, opened: section.body.opened?.frame } }),
    draw: (report) => drawReport(report),
  },
  knowledge: {
    selector: '.search-slot',
    pick: (section) => section.search?.asked,
    without: (section) => ({ ...section, search: { ...section.search, asked: undefined } }),
    draw: (asked) => drawAsked(asked),
  },
}

/**
 * Every section into `container`, each drawn afresh only when its face
 * changed (3c): a live run changes the page many times a second, and a
 * button drawn again under the pointer loses its click. A slot's part
 * (SLOTS) is drawn into it alone. A section drawn afresh keeps what was
 * typed in its fields, and their focus. `acts.promote(run, targets)`,
 * `acts.rollBack(backend, active, below)`, `acts.openGraph(name)`,
 * `acts.closeGraph()` and `acts.search(question)` are the presses.
 */
export function drawSections(container, face, acts) {
  let focus
  const elements = face.sections.map((section) => {
    const slotOf = SLOTS[section.section]
    const part = slotOf?.pick(section)
    const key = JSON.stringify(slotOf === undefined || (section.body === undefined && section.search === undefined) ? section : slotOf.without(section))
    let entry = drawn.get(section.section)
    if (entry === undefined || entry.key !== key) {
      const element = drawSection(section, acts)
      if (entry !== undefined) focus = keepFields(entry.element, element) ?? focus
      entry = { key, element, part: undefined }
      drawn.set(section.section, entry)
    }
    const slot = slotOf === undefined ? null : entry.element.querySelector(slotOf.selector)
    const partKey = part === undefined ? '' : JSON.stringify(part)
    if (slot !== null && entry.part !== partKey) {
      slot.replaceChildren(...(part === undefined ? [] : [slotOf.draw(part)]))
      entry.part = partKey
    }
    return entry.element
  })
  if (elements.length !== container.children.length || elements.some((element, index) => container.children[index] !== element)) container.replaceChildren(...elements)
  focus?.focus()
}

/** What was typed in `old`'s fields, carried to `fresh`'s of the same id; the field to focus again if one had it. */
function keepFields(old, fresh) {
  let focus
  for (const field of old.querySelectorAll('input[id]')) {
    const twin = fresh.querySelector(`#${field.id}`)
    if (twin === null) continue
    twin.value = field.value
    if (document.activeElement === field) focus = twin
  }
  return focus
}

function drawSection(section, acts) {
  const id = `section-${section.section}`
  return h(
    'section',
    { id: `${id}-region`, class: 'section', 'aria-labelledby': id, 'data-section-key': section.key },
    h('div', { class: 'section-head' }, h('h2', { id }, section.title), h('span', { class: 'meta mono' }, section.key), section.read ? h('span', { class: 'meta mono read' }, section.read) : undefined),
    section.search === undefined ? undefined : drawSearch(section.search, acts),
    stateBody(section, acts),
  )
}

/** Knowledge's search box (design 2a): a question, Search (or Return), its answer in the slot below. A form that never submits anywhere: the page asks its server. */
function drawSearch(search, acts) {
  const input = h('input', { id: 'knowledge-search', class: 'search-input', type: 'search', placeholder: search.hint, 'aria-keyshortcuts': search.key, maxlength: 1000, autocomplete: 'off', spellcheck: 'false' })
  const form = h('form', { class: 'search', role: 'search' }, h('label', { for: 'knowledge-search', class: 'small secondary' }, search.label), input, h('button', { type: 'submit', class: 'btn' }, search.button))
  form.addEventListener('submit', (event) => {
    event.preventDefault()
    acts.search(input.value)
  })
  return h('div', { class: 'stack-8' }, form, h('div', { class: 'search-slot', 'aria-live': 'polite' }))
}

/** What the question asked gave: the results best first with their scores, or why there are none. */
function drawAsked(asked) {
  return h(
    'div',
    { class: 'stack-4' },
    asked.heading === undefined ? undefined : h('div', { class: 'meta' }, asked.heading),
    asked.reading === undefined ? undefined : muted(asked.reading),
    asked.older === undefined ? undefined : h('div', { class: 'stack-4' }, h('p', { class: 'muted warning' }, asked.older.words), h('p', { class: 'muted mono meta' }, asked.older.update)),
    asked.failure === undefined ? undefined : h('p', { class: 'muted error', role: 'status' }, asked.failure),
    asked.none === undefined ? undefined : muted(asked.none),
    asked.results.map((result) => h('div', { class: 'row' }, h('span', { class: 'cell-score mono meta' }, result.score), h('span', { class: 'cell-grow small' }, `${result.decision} `, h('span', { class: 'secondary' }, result.intent)))),
  )
}

/** The opened graph's report and stats (design 2a): its summary, its facts, its busiest entities; the communities and decisions the report shows; why any is missing. */
function drawReport(report) {
  const list = (part) => (part === undefined ? undefined : h('div', {}, h('div', { class: 'meta label' }, part.title), h('ul', { class: 'facts small secondary' }, part.rows.map((row) => h('li', {}, row)))))
  return h(
    'div',
    { class: 'stack-8' },
    report.summary === undefined ? undefined : h('p', { class: 'summary' }, report.summary),
    report.facts === undefined ? undefined : muted(report.facts),
    report.older === undefined ? undefined : h('div', { class: 'stack-4' }, h('p', { class: 'muted warning' }, report.older.words), h('p', { class: 'muted mono meta' }, report.older.update)),
    report.failure === undefined ? undefined : h('p', { class: 'muted error', role: 'status' }, report.failure),
    list(report.hubs.length === 0 ? undefined : { title: 'Busiest entities', rows: report.hubs }),
    list(report.communities),
    list(report.decisions),
  )
}

/** A section's state before its body: being read, failed, too old, or shown with the stale lead. */
function stateBody(section, acts) {
  const state = section.state
  if (state.case === 'reading') return h('p', { class: 'muted' }, state.words)
  if (state.case === 'failed') return h('p', { class: 'muted error', role: 'status' }, state.words)
  if (state.case === 'older') return h('div', { class: 'stack-4' }, h('p', { class: 'muted warning' }, state.words), h('p', { class: 'muted mono meta' }, state.update))
  return h(
    'div',
    { class: 'stack-8' },
    state.stale === undefined ? undefined : h('p', { class: 'muted warning', role: 'status' }, state.stale),
    BODIES[section.section](section.body, acts),
    section.missing === undefined ? undefined : h('p', { class: 'muted meta' }, section.missing),
  )
}

const muted = (words) => h('p', { class: 'muted' }, words)

const BODIES = {
  jobs: (body) =>
    body.rows.length === 0 ? muted(body.empty) : h('div', {}, body.rows.map((job) => h('div', { class: 'row' }, h('span', { class: 'accent small' }, job.what), h('span', { class: 'meta mono' }, job.command)))),
  roles: (body) =>
    h(
      'div',
      {},
      body.lead === undefined ? undefined : muted(body.lead),
      body.rows.map((role) => h('div', { class: 'row' }, h('span', { class: 'cell-role small secondary' }, role.role), h('span', { class: body.textual ? 'small mono pre' : 'small' }, role.backend), h('span', { class: 'meta' }, role.from))),
    ),
  models: (body) =>
    body.empty !== undefined
      ? muted(body.empty)
      : h(
          'div',
          { class: 'stack-10' },
          body.groups.map((group) =>
            h(
              'div',
              {},
              h('div', { class: 'meta label' }, group.title),
              group.rows.map((model) =>
                h(
                  'div',
                  { class: 'row' },
                  h('span', { class: 'cell-name small wrap' }, model.name),
                  h('span', { class: 'cell-type meta' }, model.type),
                  h('span', { class: 'cell-grow small secondary wrap' }, model.note === undefined ? model.model : `${model.model} · ${model.note}`),
                  h('span', { class: model.state === 'ok' ? 'cell-end meta' : 'cell-end meta warning' }, model.state),
                ),
              ),
            ),
          ),
        ),
  training: (body, acts) =>
    h(
      'div',
      { class: 'stack-8' },
      muted(body.empty ?? body.summary),
      body.live === undefined ? undefined : h('div', { class: 'live-slot' }),
      body.pipeline === undefined ? undefined : muted(body.pipeline),
      body.empty === undefined ? muted(body.cycle) : undefined,
      body.recent.length === 0
        ? undefined
        : h(
            'div',
            {},
            h('div', { class: 'meta' }, 'Recent runs'),
            body.recent.map((run) =>
              h(
                'div',
                { class: 'row row-act' },
                h('span', { class: 'cell-name mono small' }, run.id),
                h('span', { class: 'cell-grow small secondary' }, run.words),
                run.promote === undefined ? undefined : actButton(run.promote, () => acts.promote(run.promote.run, run.promote.targets)),
              ),
            ),
          ),
    ),
  ledger: (body, acts) =>
    body.empty !== undefined
      ? muted(body.empty)
      : h(
          'div',
          { class: 'stack-12' },
          body.ledgers.map((ledger) =>
            h(
              'div',
              { class: 'card' },
              h(
                'div',
                { class: 'card-head' },
                h('span', { class: 'strong small' }, ledger.backend),
                ledger.rollBack === undefined ? undefined : actButton(ledger.rollBack, () => acts.rollBack(ledger.rollBack.backend, ledger.rollBack.active, ledger.rollBack.below), 'push'),
              ),
              ledger.versions.length === 0 ? undefined : h('div', { class: 'timeline-wrap' }, svgOf(timelineChart(ledger.backend, ledger.versions))),
              ledger.undated.map((version) =>
                h(
                  'div',
                  { class: ['row', version.pruned && 'pruned'] },
                  h('span', { class: ['cell-version small', version.active && 'strong accent'] }, version.active ? `${version.version} · active` : version.version),
                  h('span', { class: 'cell-name mono meta' }, version.run),
                  h('span', { class: 'cell-grow small secondary' }, version.words),
                  h('span', { class: 'cell-end meta' }, version.eval),
                ),
              ),
            ),
          ),
        ),
  graphs: (body, acts) =>
    body.empty !== undefined
      ? muted(body.empty)
      : h(
          'div',
          { class: 'stack-10' },
          h(
            'div',
            {},
            body.rows.map((graph) =>
              h(
                'div',
                { class: 'row row-act' },
                h('span', { class: 'cell-role small strong' }, graph.name),
                h('span', { class: 'cell-grow small secondary wrap' }, graph.words),
                button(graph.open.label, () => (graph.open.opened ? acts.closeGraph() : acts.openGraph(graph.open.name)), { class: graph.open.opened ? 'btn btn-quiet' : 'btn', 'aria-expanded': graph.open.opened ? 'true' : 'false' }),
              ),
            ),
          ),
          body.opened === undefined
            ? undefined
            : h(
                'div',
                { class: 'graph-open' },
                h('div', { class: 'graph-report-slot', 'aria-live': 'polite' }),
                // The CLI's own page, sandboxed to scripts alone: an opaque origin, no cookie, nothing of this page's (the server's /graph/<name> policy).
                h('iframe', { class: 'graph-frame', sandbox: 'allow-scripts', src: graphPage(body.opened.frame.name), title: body.opened.frame.title, referrerpolicy: 'no-referrer' }),
              ),
        ),
  knowledge: (body) =>
    h(
      'div',
      { class: 'stack-10' },
      body.empty === undefined ? undefined : muted(body.empty),
      body.rows.length === 0
        ? undefined
        : h(
            'div',
            {},
            h('div', { class: 'meta' }, 'Newest records'),
            body.rows.map((record) => h('div', { class: 'row' }, h('span', { class: 'cell-grow small' }, `${record.decision} `, h('span', { class: 'secondary' }, record.intent)), h('span', { class: 'cell-end meta' }, `${record.status} · ${record.when}`))),
          ),
      body.more === undefined ? undefined : muted(body.more),
    ),
}

/** An action's button: its label; while another runs, marked busy (a press is then refused, saying which). */
function actButton(act, onPress, extra) {
  return button(act.label, onPress, { class: ['btn', extra], 'aria-disabled': act.busy ? 'true' : undefined, 'data-act': act.kind })
}

/** The live view (design 2a's Live): the pipeline and where its news comes from, its stages, the newest iteration, a note. */
function drawLive(live) {
  return h(
    'div',
    { class: 'card live stack-8', 'aria-live': 'polite' },
    h('div', { class: 'section-head' }, h('span', { class: 'strong small' }, `Live: ${live.pipeline}`), h('span', { class: 'meta' }, live.source)),
    live.stages.length === 0
      ? undefined
      : h(
          'ol',
          { class: 'stages small' },
          live.stages.map((stage) => h('li', { class: stage.state === 'passed' ? 'stage-passed' : stage.state === 'pending' ? 'stage-pending' : stage.state === 'failed' ? 'stage-failed' : 'stage-active' }, `${stage.label} · ${stage.state}`)),
        ),
    live.latest === undefined ? undefined : h('p', { class: 'muted mono' }, live.latest),
    live.chart === undefined ? undefined : h('div', { class: 'chart-wrap' }, svgOf(lossChart(live.chart.points, live.chart.iterations, undefined, live.chart.stages))),
    live.note === undefined ? undefined : muted(live.note),
  )
}
