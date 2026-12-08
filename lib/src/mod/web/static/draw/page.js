// The page drawn from its face (words/sections.js), as design 2a draws it
// (lib/design/prototype/source/presentation/mod/Views/WebPage.tsx): the
// header (the binary's version and channel, Read again on r), then one
// column of the pane's sections in its order, each headed by its title,
// its key and the read it draws, its body after its state. Classes only;
// the look is styles.css's.
import { h } from './dom.js'

/** The header's words, into the elements index.html holds. */
export function drawHeader(elements, header) {
  elements.title.textContent = header.title
  elements.version.textContent = header.build === '' ? header.version : `${header.version} · ${header.build}`
  elements.readAgainLabel.textContent = header.readAgain
  elements.readAgainKey.textContent = header.keys
  elements.readAgain.setAttribute('aria-busy', header.reading ? 'true' : 'false')
}

/** Every section, drawn afresh into `container`. */
export function drawSections(container, face) {
  container.replaceChildren(...face.sections.map(drawSection))
}

function drawSection(section) {
  const id = `section-${section.section}`
  return h(
    'section',
    { id: `${id}-region`, class: 'section', 'aria-labelledby': id, 'data-section-key': section.key },
    h('div', { class: 'section-head' }, h('h2', { id }, section.title), h('span', { class: 'meta mono' }, section.key), section.read ? h('span', { class: 'meta mono read' }, section.read) : undefined),
    stateBody(section),
  )
}

/** A section's state before its body: being read, failed, too old, or shown with the stale lead. */
function stateBody(section) {
  const state = section.state
  if (state.case === 'reading') return h('p', { class: 'muted' }, state.words)
  if (state.case === 'failed') return h('p', { class: 'muted error', role: 'status' }, state.words)
  if (state.case === 'older') return h('div', { class: 'stack-4' }, h('p', { class: 'muted warning' }, state.words), h('p', { class: 'muted mono meta' }, state.update))
  return h(
    'div',
    { class: 'stack-8' },
    state.stale === undefined ? undefined : h('p', { class: 'muted warning', role: 'status' }, state.stale),
    BODIES[section.section](section.body),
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
  training: (body) =>
    h(
      'div',
      { class: 'stack-8' },
      muted(body.empty ?? body.summary),
      body.pipeline === undefined ? undefined : muted(body.pipeline),
      body.empty === undefined ? muted(body.cycle) : undefined,
      body.recent.length === 0
        ? undefined
        : h('div', {}, h('div', { class: 'meta' }, 'Recent runs'), body.recent.map((run) => h('div', { class: 'row' }, h('span', { class: 'cell-name mono small' }, run.id), h('span', { class: 'cell-grow small secondary' }, run.words)))),
    ),
  ledger: (body) =>
    body.empty !== undefined
      ? muted(body.empty)
      : h(
          'div',
          { class: 'stack-12' },
          body.ledgers.map((ledger) =>
            h(
              'div',
              { class: 'card' },
              h('div', { class: 'card-head' }, h('span', { class: 'strong small' }, ledger.backend)),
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
