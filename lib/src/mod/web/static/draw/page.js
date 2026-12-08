// The page drawn from its face (words/sections.js), as design 2a draws it
// (lib/design/prototype/source/presentation/mod/Views/WebPage.tsx): the
// header (the binary's version and channel, Read again on r), then one
// column of the pane's sections in its order, each headed by its title,
// its key and the read it draws, its body after its state. Since 3c the
// Promote and Roll back buttons (handed their presses as `acts`) and the
// live view. Classes only; the look is styles.css's.
import { button, h } from './dom.js'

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
 * Every section into `container`, each drawn afresh only when its face
 * changed (3c): a live run changes the page many times a second, and a
 * button drawn again under the pointer loses its click. The live view is
 * drawn into its own slot in Training, so its news leaves the rest standing.
 * `acts.promote(run, targets)` and `acts.rollBack(backend, active, below)`
 * are the buttons' presses.
 */
export function drawSections(container, face, acts) {
  const elements = face.sections.map((section) => {
    const live = section.body?.live
    const key = JSON.stringify(live === undefined ? section : { ...section, body: { ...section.body, live: live !== undefined } })
    let entry = drawn.get(section.section)
    if (entry === undefined || entry.key !== key) {
      entry = { key, element: drawSection(section, acts), live: undefined }
      drawn.set(section.section, entry)
    }
    const slot = entry.element.querySelector('.live-slot')
    const liveKey = live === undefined ? '' : JSON.stringify(live)
    if (slot !== null && entry.live !== liveKey) {
      slot.replaceChildren(...(live === undefined ? [] : [drawLive(live)]))
      entry.live = liveKey
    }
    return entry.element
  })
  if (elements.length !== container.children.length || elements.some((element, index) => container.children[index] !== element)) container.replaceChildren(...elements)
}

function drawSection(section, acts) {
  const id = `section-${section.section}`
  return h(
    'section',
    { id: `${id}-region`, class: 'section', 'aria-labelledby': id, 'data-section-key': section.key },
    h('div', { class: 'section-head' }, h('h2', { id }, section.title), h('span', { class: 'meta mono' }, section.key), section.read ? h('span', { class: 'meta mono read' }, section.read) : undefined),
    stateBody(section, acts),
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
              ledger.versions.map((version) =>
                h(
                  'div',
                  { class: ['row', version.pruned && 'pruned'] },
                  h('span', { class: ['cell-version small', version.active && 'strong accent'] }, version.active ? `${version.version} · active` : version.version),
                  h('span', { class: 'cell-name mono meta' }, version.run),
                  h('span', { class: 'cell-grow small secondary' }, `promoted ${version.promoted}`),
                  h('span', { class: 'cell-end meta' }, version.pruned ? 'pruned' : `eval ${version.eval}`),
                ),
              ),
            ),
          ),
        ),
  graphs: (body) =>
    body.empty !== undefined ? muted(body.empty) : h('div', {}, body.rows.map((graph) => h('div', { class: 'row' }, h('span', { class: 'cell-role small strong' }, graph.name), h('span', { class: 'cell-grow small secondary wrap' }, graph.words)))),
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
    live.note === undefined ? undefined : muted(live.note),
  )
}
