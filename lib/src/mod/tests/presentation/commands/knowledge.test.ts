// `/apogee graphs` and `/apogee knowledge <question>` (2b): each the CLI's own
// read, its document formatted -- every graph with its kind and size, the top
// five records that answer a question with their branch and date -- over the
// recordings of a binary with the CLI's 58b. On a binary without it, each says
// the binary is too old and how to update it, and the rest of the mod works.
import { expect, test } from 'claude-code/testing'

import { apogee, either, scripted, served } from '../../support/apogee'
import { GRAPH_LIST_REFUSED_OLDER_HANDMADE, KNOWLEDGE_QUERY_REFUSED_OLDER_HANDMADE } from '../../support/handmade'
import { BIN, DEV_VERSION, RELEASE_VERSION, START, machine } from '../../support/machine'
import {
  GRAPH_LIST,
  GRAPH_LIST_EMPTY,
  GRAPH_LIST_UNREADABLE,
  KNOWLEDGE_NO_COLLECTION_ERR,
  KNOWLEDGE_QUERY,
  KNOWLEDGE_QUERY_NONE,
  MODELS_LIST_ADAPTERS,
} from '../../support/recorded'

const FOUND = { [`${BIN}/apogee`]: { stdout: RELEASE_VERSION } }
const GRAPHS = 'graph list --output-format json'
const QUERY = (question: string): string => `knowledge query --top-k 5 --rerank off --output-format json -- ${question}`
const UPDATE = 'Update it with: curl -fsSL https://raw.githubusercontent.com/QuantumCompiler/Apogee/stable/lib/scripts/install.sh | bash'

test('/apogee graphs runs graph list as a document and shows every graph with its kind and size', async ($, on) => {
  const made = machine(on, FOUND, undefined, { script: scripted({ [GRAPHS]: { stdout: GRAPH_LIST } }) })
  await $.session.start(START)

  const { text } = await apogee($, 'graphs')

  expect(made.runs.at(-1)).toEqual({ argv: [`${BIN}/apogee`, 'graph', 'list', '--output-format', 'json'], init: { timeoutMs: 30_000 } })
  expect(text).toBe(
    [
      'apogee graph list: 3 graphs',
      '  shop · named · 6 nodes, 6 edges · last built 2026-11-29T01:02:10Z',
      '  idle · named · not built',
      '  notes · collection · 2 nodes, 1 edge · last built 2026-11-29T01:02:10Z',
    ].join('\n'),
  )
})

test("/apogee graphs says a graph whose store could not be read in its row's words", async ($, on) => {
  machine(on, FOUND, undefined, { script: scripted({ [GRAPHS]: { stdout: GRAPH_LIST_UNREADABLE } }) })
  await $.session.start(START)

  const { text } = await apogee($, 'graphs')

  expect(text?.split('\n')).toContain('  broken · named · unreadable: database error: file is not a database')
  expect(text).toStartWith('apogee graph list: 4 graphs')
})

test('/apogee graphs with no graph says so in plain words', async ($, on) => {
  machine(on, FOUND, undefined, { script: scripted({ [GRAPHS]: { stdout: GRAPH_LIST_EMPTY } }) })
  await $.session.start(START)

  expect((await apogee($, 'graphs')).text).toBe('apogee graph list: 0 graphs\n\nNo graph yet: none is configured, and no collection holds one.')
})

test('/apogee graphs says a field the document lacked under what it shows', async ($, on) => {
  machine(on, FOUND, undefined, { script: scripted({ [GRAPHS]: { stdout: '{"data":[{"name":"shop","kind":"named","built":true,"edges":3,"last_build":null}],"object":"list"}' } }) })
  await $.session.start(START)

  expect((await apogee($, 'graphs')).text).toBe('apogee graph list: 1 graph\n  shop · named · ? nodes, 3 edges\n\nThe document lacked: data[0].nodes')
})

test('/apogee knowledge runs the query as a document and shows the top records with their branch and date', async ($, on) => {
  const made = machine(on, FOUND, undefined, { script: scripted({ [QUERY('cancel button')]: { stdout: KNOWLEDGE_QUERY } }) })
  await $.session.start(START)

  const { text } = await apogee($, 'knowledge cancel button')

  expect(made.runs.at(-1)).toEqual({
    argv: [`${BIN}/apogee`, 'knowledge', 'query', '--top-k', '5', '--rerank', 'off', '--output-format', 'json', '--', 'cancel button'],
    init: { timeoutMs: 30_000 },
  })
  expect(text).toBe(
    [
      'apogee knowledge query: 2 records in knowledge for "cancel button" (lexical)',
      '  kr-20261129T010215Z-a6d9ef · shipped · ux · captured 2026-11-29T01:02:15.393720Z · score 0.6203',
      '    A cancel button beside back confused testers, so checkout keeps back alone.',
      '    Decision: Remove the cancel button. -> APO-31',
      '  kr-20261129T010216Z-5e2e91 · shipped · ux · captured 2026-11-29T01:02:16.556804Z · score 0.6165',
      '    We dropped the cancel button because testers kept mistaking it for back.',
      '    Decision: No cancel button at checkout.',
    ].join('\n'),
  )
})

test('/apogee knowledge with nothing that answers says so, and with no question says its usage and runs nothing', async ($, on) => {
  const made = machine(on, FOUND, undefined, { script: scripted({ [QUERY('zebra crossing')]: { stdout: KNOWLEDGE_QUERY_NONE } }) })
  await $.session.start(START)

  expect((await apogee($, 'knowledge zebra crossing')).text).toBe('apogee knowledge query: 0 records in knowledge for "zebra crossing" (lexical)\n\nNo record answers it.')
  const before = made.runs.length
  const { text } = await apogee($, 'knowledge')

  expect(text).toStartWith('knowledge takes a question: /apogee knowledge <question>.')
  expect(text).toContain('/apogee knowledge <question>')
  expect(made.runs.length).toBe(before)
})

test("/apogee knowledge says the search's notes, and a judge's reorder where the document says one ran", async ($, on) => {
  const document = JSON.stringify({ ...JSON.parse(KNOWLEDGE_QUERY), records: [JSON.parse(KNOWLEDGE_QUERY).records[0]], reranked: true, notes: ['knowledge was searched lexical: its records have no vectors'] })
  machine(on, FOUND, undefined, { script: scripted({ [QUERY('cancel')]: { stdout: document } }) })
  await $.session.start(START)

  const lines = (await apogee($, 'knowledge cancel')).text?.split('\n') ?? []

  expect(lines.slice(0, 2)).toEqual(['apogee knowledge query: 1 record in knowledge for "cancel" (lexical, reranked)', '  Note: knowledge was searched lexical: its records have no vectors'])
})

test("/apogee knowledge where no record was ever captured says the CLI's refusal in its words", async ($, on) => {
  machine(on, FOUND, undefined, { script: scripted({ [QUERY('cancel button')]: { exitCode: 1, stderr: KNOWLEDGE_NO_COLLECTION_ERR } }) })
  await $.session.start(START)

  expect((await apogee($, 'knowledge cancel button')).text).toBe(
    `${BIN}/apogee knowledge query --top-k 5 --rerank off --output-format json -- 'cancel button' answered no document: exited with status 1: apogee knowledge: no knowledge collection named 'knowledge' -- capture a record first with 'apogee knowledge capture'`,
  )
})

test('on a binary without the graph and knowledge reads, both say it is too old and how to update it, and the rest of the mod works', async ($, on) => {
  const made = machine(on, FOUND, undefined, {
    script: either(
      served(),
      scripted({
        [GRAPHS]: GRAPH_LIST_REFUSED_OLDER_HANDMADE,
        [QUERY('cancel button')]: KNOWLEDGE_QUERY_REFUSED_OLDER_HANDMADE,
        'models list --output-format json': { stdout: MODELS_LIST_ADAPTERS },
      }),
    ),
  })
  await $.session.start(START)

  expect((await apogee($, 'graphs')).text).toBe(
    `Apogee 0.1.9 at ${BIN}/apogee is too old to list graphs: graph list --output-format json came with Apogee 0.2.2, and this binary refused it. ${UPDATE}`,
  )
  expect((await apogee($, 'knowledge cancel button')).text).toBe(
    `Apogee 0.1.9 at ${BIN}/apogee is too old to answer from the knowledge records: knowledge query --output-format json came with Apogee 0.2.2, and this binary refused it. ${UPDATE}`,
  )
  expect((await apogee($, 'models')).text).toStartWith('apogee models list: 4 rows')
  expect(made.tools.length).toBe(23)
})

test('on the dev channel, the update named is the dev install', { options: { channel: 'dev' } }, async ($, on) => {
  machine(on, { [`${BIN}/apogee-dev`]: { stdout: DEV_VERSION } }, undefined, { script: scripted({ [GRAPHS]: GRAPH_LIST_REFUSED_OLDER_HANDMADE }) })
  await $.session.start(START)

  expect((await apogee($, 'graphs')).text).toBe(
    `Apogee 0.2.0 at ${BIN}/apogee-dev is too old to list graphs: graph list --output-format json came with Apogee 0.2.2, and this binary refused it. Update it with: make -C lib/src/cli install MODE=dev`,
  )
})

test('a test-channel binary is updated by the test install', async ($, on) => {
  machine(on, { [`${BIN}/apogee-test`]: { stdout: 'apogee 0.2.0 (0bec6e7c, 2026-10-26, macos-arm64)\nchannel: test\n' } }, undefined, {
    script: scripted({ [GRAPHS]: GRAPH_LIST_REFUSED_OLDER_HANDMADE }),
  })
  await $.session.start(START)

  expect((await apogee($, 'graphs')).text).toEndWith(`${BIN}/apogee-test is too old to list graphs: graph list --output-format json came with Apogee 0.2.2, and this binary refused it. Update it with: make -C lib/src/cli install MODE=test`)
})

test('a failure that is no refusal of the words is said as any read failure is, never as too old', async ($, on) => {
  machine(on, FOUND, undefined, { script: scripted({ [GRAPHS]: { exitCode: 1, stderr: 'apogee graph: config.json: cannot open config file\n' } }) })
  await $.session.start(START)

  expect((await apogee($, 'graphs')).text).toBe(`${BIN}/apogee graph list --output-format json answered no document: exited with status 1: apogee graph: config.json: cannot open config file`)
})
