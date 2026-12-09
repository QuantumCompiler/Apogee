// The pane's Knowledge section (2b): every graph `graph list` names, with its
// kind and size, and the newest records `knowledge list` lists, each with its
// branch and date -- read with the pane's other documents (at its open, on
// Read again, after a confirmed command), never polled, and offering no
// button: refreshing a graph is the CLI's. On a binary without `graph list`
// the section says it is too old and how to update it, and the rest of the
// pane is drawn.
import { expect, test } from 'claude-code/testing'

import { apogee, either, served } from '../../support/apogee'
import { GRAPH_LIST_REFUSED_OLDER_HANDMADE, KNOWLEDGE_LIST_EMPTY_HANDMADE } from '../../support/handmade'
import { BIN, RELEASE_VERSION, START, machine } from '../../support/machine'
import type { Machine } from '../../support/machine'
import { DETAILED, GRAPH_LIST as GRAPH_LIST_WORDS, KNOWLEDGE_LIST as KNOWLEDGE_LIST_WORDS, MODELS_STATUS, SURFACES, TRAIN_STATUS, buttons, lines, mountPane, paneReads, ranCount } from '../../support/pane'
import type { MountedPane } from '../../support/pane'
import {
  GRAPH_LIST,
  GRAPH_LIST_EMPTY,
  GRAPH_LIST_UNREADABLE,
  KNOWLEDGE_LIST,
  KNOWLEDGE_NO_COLLECTION_ERR,
  MODELS_LIST_ADAPTERS,
  MODELS_STATUS_CHAT,
  TRAIN_STATUS_NONE,
  TRAIN_VERSIONS_ADAPTERS,
} from '../../support/recorded'
import type { Answer } from '../../support/machine'

const FOUND = { [`${BIN}/apogee`]: { stdout: RELEASE_VERSION } }

/** The pane's documents, the Knowledge section's as given. */
function reads(graphs: Answer, knowledge: Answer) {
  return paneReads({
    models: { stdout: MODELS_LIST_ADAPTERS },
    roles: { stdout: MODELS_STATUS_CHAT },
    training: { stdout: TRAIN_STATUS_NONE },
    ledger: { stdout: TRAIN_VERSIONS_ADAPTERS },
    graphs,
    knowledge,
  })
}

/** The Knowledge section's lines, its heading first. */
async function knowledge(ui: MountedPane): Promise<string[]> {
  const drawn = await lines(ui)

  return drawn.slice(drawn.indexOf('Knowledge'))
}

async function opened($: Parameters<typeof apogee>[0], made: Machine): Promise<void> {
  await $.session.start(START)
  await apogee($, 'pane')
  await made.clock.settle()
}

test('the Knowledge section shows every graph with its kind and size, and the five newest records with their branch and date, on every surface', DETAILED, async ($, on) => {
  const made = machine(on, FOUND, undefined, { script: either(served(), reads({ stdout: GRAPH_LIST }, { stdout: KNOWLEDGE_LIST })) })
  await opened($, made)

  for (const surface of SURFACES) {
    const ui = await mountPane($, surface)

    expect(await knowledge(ui)).toEqual([
      'Knowledge',
      'Graphs',
      'shop · named · 6 nodes, 6 edges · last built 2026-11-29T01:02:10Z',
      'idle · named · not built',
      'notes · collection · 2 nodes, 1 edge · last built 2026-11-29T01:02:10Z',
      'Newest records',
      'kr-20261129T010216Z-5e2e91 · shipped · ux · captured 2026-11-29T01:02:16.556804Z',
      'We dropped the cancel button because testers kept mistaking it for back.',
      'kr-20261129T010215Z-a6d9ef · shipped · ux · captured 2026-11-29T01:02:15.393720Z',
      'A cancel button beside back confused testers, so checkout keeps back alone.',
      'kr-20261129T010214Z-bf5644 · shipped · product · captured 2026-11-29T01:02:14.226859Z',
      'We price in cents so no total is ever rounded twice.',
      'kr-20261129T010213Z-b9ae78 · shipped · eng · captured 2026-11-29T01:02:13.076461Z',
      'Atlas is the only writer because the warehouse cannot ingest raw feeds.',
      'kr-20261129T010211Z-87fb0a · rejected · ux · captured 2026-11-29T01:02:11.913985Z',
      'We tried a second checkout page and testers got lost between the two.',
      '1 more record in knowledge: /apogee knowledge <question> finds the ones that answer it.',
    ])
    // No refresh: the section offers no button of its own.
    expect((await buttons(ui)).map(button => button.key)).toEqual(['reread'])
    await ui.unmount()
  }
})

test('the section reads graph list and knowledge list once at the open and on Read again, never on the poll', DETAILED, async ($, on) => {
  const made = machine(on, FOUND, undefined, { script: either(served(), reads({ stdout: GRAPH_LIST }, { stdout: KNOWLEDGE_LIST })) })
  await opened($, made)
  expect([ranCount(made, GRAPH_LIST_WORDS), ranCount(made, KNOWLEDGE_LIST_WORDS)]).toEqual([1, 1])
  expect(made.runs.find(run => run.argv.slice(1).join(' ') === GRAPH_LIST_WORDS)?.init).toEqual({ timeoutMs: 30_000 })
  const polled = ranCount(made, TRAIN_STATUS)

  await made.clock.advance(30_000)
  expect(ranCount(made, TRAIN_STATUS)).toBeGreaterThan(polled)
  expect([ranCount(made, GRAPH_LIST_WORDS), ranCount(made, KNOWLEDGE_LIST_WORDS)]).toEqual([1, 1])

  const ui = await mountPane($, 'desktop')
  await ui.press({ key: 'reread' })
  expect([ranCount(made, GRAPH_LIST_WORDS), ranCount(made, KNOWLEDGE_LIST_WORDS)]).toEqual([2, 2])
  await ui.unmount()
})

test("a graph whose store could not be read is said in its row's words", DETAILED, async ($, on) => {
  const made = machine(on, FOUND, undefined, { script: either(served(), reads({ stdout: GRAPH_LIST_UNREADABLE }, { stdout: KNOWLEDGE_LIST })) })
  await opened($, made)

  for (const surface of SURFACES) {
    const ui = await mountPane($, surface)

    expect(await knowledge(ui)).toContain('broken · named · unreadable: database error: file is not a database')
    await ui.unmount()
  }
})

test('no graph and no record are said in plain words', DETAILED, async ($, on) => {
  const made = machine(on, FOUND, undefined, { script: either(served(), reads({ stdout: GRAPH_LIST_EMPTY }, { stdout: KNOWLEDGE_LIST_EMPTY_HANDMADE })) })
  await opened($, made)

  for (const surface of SURFACES) {
    const ui = await mountPane($, surface)

    expect(await knowledge(ui)).toEqual(['Knowledge', 'Graphs', 'No graph yet: none is configured, and no collection holds one.', 'Newest records', 'No knowledge records yet.'])
    await ui.unmount()
  }
})

test("a home where no record was ever captured says the CLI's refusal in its words", DETAILED, async ($, on) => {
  const made = machine(on, FOUND, undefined, { script: either(served(), reads({ stdout: GRAPH_LIST }, { exitCode: 1, stderr: KNOWLEDGE_NO_COLLECTION_ERR })) })
  await opened($, made)

  for (const surface of SURFACES) {
    const ui = await mountPane($, surface)

    expect((await knowledge(ui)).slice(-2)).toEqual([
      'Newest records',
      `${BIN}/apogee knowledge list --output-format json answered no document: exited with status 1: apogee knowledge: no knowledge collection named 'knowledge' -- capture a record first with 'apogee knowledge capture'`,
    ])
    await ui.unmount()
  }
})

test('on a binary without graph list, the section says it is too old and how to update it, and the rest of the pane is drawn', DETAILED, async ($, on) => {
  const made = machine(on, FOUND, undefined, { script: either(served(), reads(GRAPH_LIST_REFUSED_OLDER_HANDMADE, { stdout: KNOWLEDGE_LIST })) })
  await opened($, made)

  for (const surface of SURFACES) {
    const ui = await mountPane($, surface)
    const drawn = await lines(ui)

    expect((await knowledge(ui)).slice(0, 4)).toEqual([
      'Knowledge',
      'Graphs',
      `Apogee 0.1.9 at ${BIN}/apogee is too old to list graphs: graph list --output-format json came with Apogee 0.2.2, and this binary refused it. Update it with: curl -fsSL https://raw.githubusercontent.com/QuantumCompiler/Apogee/stable/lib/scripts/install.sh | bash`,
      'Newest records',
    ])
    expect(drawn).toContain('kr-20261129T010216Z-5e2e91 · shipped · ux · captured 2026-11-29T01:02:16.556804Z')
    expect(drawn).toContain('q4 · llamacpp · tiny-Q4_K_M.gguf · ok')
    expect(drawn).toContain('Nothing trained yet: no runs, no pipeline, no cycle.')
    expect(drawn).toContain('tuned · active v1')
    await ui.unmount()
  }
})

test('a later failure that is no refusal of the words is said as itself, never as too old', DETAILED, async ($, on) => {
  let graphs: Answer = GRAPH_LIST_REFUSED_OLDER_HANDMADE
  const made = machine(on, FOUND, undefined, {
    script: either(served(), (args, init) => (args.join(' ') === GRAPH_LIST_WORDS ? graphs : reads(graphs, { stdout: KNOWLEDGE_LIST })(args, init))),
  })
  await opened($, made)
  graphs = { exitCode: 1, stderr: 'apogee graph: config.json: cannot open config file\n' }

  for (const surface of SURFACES) {
    const ui = await mountPane($, surface)
    await ui.press({ key: 'reread' })

    expect((await knowledge(ui)).slice(1, 3)).toEqual([
      'Graphs',
      `${BIN}/apogee graph list --output-format json answered no document: exited with status 1: apogee graph: config.json: cannot open config file`,
    ])
    await ui.unmount()
  }
})

test('before the section is read, each half says it is reading', DETAILED, async ($, on) => {
  let isSlow = false
  const made = machine(on, FOUND, undefined, {
    script: either(served(), async (args, init) => {
      if (isSlow && args.join(' ') === MODELS_STATUS) await made.clock.sleep(5_000)

      return reads({ stdout: GRAPH_LIST }, { stdout: KNOWLEDGE_LIST })(args, init)
    }),
  })
  await $.session.start(START)
  await made.clock.settle()
  isSlow = true
  await apogee($, 'pane')
  await made.clock.advance(1)

  for (const surface of SURFACES) {
    const ui = await mountPane($, surface)

    expect(await knowledge(ui)).toEqual(['Knowledge', 'Graphs', 'Reading graph list…', 'Newest records', 'Reading knowledge list…'])
    await ui.unmount()
  }
})
