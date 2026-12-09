// The pane as the browser UI's glance (3d, the `pane` option unset or
// `glance`; design 2a's PaneGlance): the widget's line, whether Apogee's page
// runs and since when, its tabs and jobs, the binary and channel it drives,
// the link (its token elided as shown), Open, Copy link and Stop -- Start
// when none runs -- each press asserted, the state file read at the open and
// every 15 s while shown, a stale heartbeat said as not running, and the
// detailed pane where the page cannot run. Each test runs on each surface.
import { expect, test } from 'claude-code/testing'
import type { Engine } from 'claude-code/testing'

import { apogee, either, served } from '../../support/apogee'
import { BIN, START } from '../../support/machine'
import type { Machine, World } from '../../support/machine'
import { DETAILED, SURFACES, buttons, lines, mountPane, paneReads } from '../../support/pane'
import type { MountedPane } from '../../support/pane'
import { MODELS_LIST_ADAPTERS, MODELS_STATUS_CHAT, TRAIN_STATUS_PIPELINE_RUNNING, TRAIN_VERSIONS_ADAPTERS } from '../../support/recorded'
import { OPEN, RELEASE_BINARY, STATE_PATH, SYSTEM, URL, XCODE_SELECT, opened, serverRuns, stamp, webJson, webMachine } from '../../support/web'
import type { ServerTurn } from '../../support/web'

/** The pane's documents, as recorded: the widget's line reads training and the ledger. */
const DOCUMENTS = either(
  served(),
  paneReads({ models: { stdout: MODELS_LIST_ADAPTERS }, roles: { stdout: MODELS_STATUS_CHAT }, training: { stdout: TRAIN_STATUS_PIPELINE_RUNNING }, ledger: { stdout: TRAIN_VERSIONS_ADAPTERS } }),
)

/** The widget's line over those documents. */
const LINE = 'Apogee: 1 run training · based v1, q4 v1, tuned v1'

/** The last line of every glance: where the detailed pane went. */
const SETTING = 'The detailed pane, as it was, is kept behind the pane option (detailed) for v0.2.4.'

/** A machine with the browser UI's world and the pane's recorded documents. */
function glanceMachine(on: Parameters<typeof webMachine>[0], world: World & { homebrew?: string | null; turn?: ServerTurn } = {}): Machine {
  return webMachine(on, { script: DOCUMENTS, ...world })
}

/** A live server for the release binary, started a minute ago, heard from 5 s ago, with two tabs and one job. */
function serving(made: Machine, heardAgo = 5_000): void {
  const now = made.clock.now()
  made.files[STATE_PATH] = webJson({ startedAt: stamp(now - 60_000), heartbeatAt: stamp(now - heardAgo), tabs: 2, jobs: 1 })
}

/** The session started and the pane opened, its first reads done. */
async function openedPane(made: Machine, $: Engine): Promise<void> {
  await $.session.start(START)
  await apogee($, 'pane')
  await made.clock.settle()
}

/** The glance's Markdown link, as its text. */
async function link(ui: MountedPane): Promise<string[]> {
  return (await ui.findAll({ type: 'Markdown' })).map(one => one.text)
}

/** The running glance's facts, as the machine's server names them. */
function runningLines(made: Machine): string[] {
  const started = stamp(made.clock.now() - 60_000).replace('T', ' ').slice(0, 16)

  return [
    LINE,
    `Apogee's page is running, since ${started} UTC.`,
    'Tabs: 2',
    'Jobs: 1',
    `Drives: ${RELEASE_BINARY} · apogee 0.1.9 (7072bdf, 2026-10-19, macos-arm64) · release channel`,
    'Runs on: /Applications/Xcode.app/Contents/Developer/usr/bin/python3 3.9.6',
    'Heard from: 5 s ago',
  ]
}

for (const surface of SURFACES) {
  test(`with the pane option unset the pane is the glance: running, since when, tabs, jobs, what it drives, the link, Open, Copy link and Stop (${surface})`, async ($, on) => {
    const made = glanceMachine(on)
    serving(made)
    await openedPane(made, $)

    const ui = await mountPane($, surface)

    expect(await lines(ui)).toEqual([...runningLines(made), 'It stops by itself after 30 minutes with no tab open.', SETTING])
    expect(await link(ui)).toEqual([`[http://127.0.0.1:49843/open?token=…](${URL})`])
    expect(await buttons(ui)).toEqual([
      { key: 'web:open', label: 'Open' },
      { key: 'web:copy', label: 'Copy link' },
      { key: 'web:stop', label: 'Stop' },
    ])
    await ui.unmount()
  })

  test(`Open hands the link to the opener and says so; Copy link puts it on the clipboard and says so (${surface})`, async ($, on) => {
    const made = glanceMachine(on)
    serving(made)
    await openedPane(made, $)
    const ui = await mountPane($, surface)

    await ui.press({ key: 'web:open' })
    await made.clock.settle()
    const afterOpen = (await lines(ui)).at(-2)
    await ui.press({ key: 'web:copy' })
    await made.clock.settle()

    expect(opened(made)).toEqual([[OPEN, URL]])
    expect(afterOpen).toBe('Opened in your browser.')
    expect(made.copies).toEqual([{ text: URL, surface }])
    expect((await lines(ui)).at(-2)).toBe('Copied the link. Paste it into your browser: the page opens and the address bar drops its token.')
    expect(serverRuns(made)).toEqual([])
    await ui.unmount()
  })

  test(`Stop runs main.py stop at once, says how many tabs it closed, and the glance offers Start (${surface})`, async ($, on) => {
    const made = glanceMachine(on)
    serving(made)
    await openedPane(made, $)
    const ui = await mountPane($, surface)

    await ui.press({ key: 'web:stop' })
    await made.clock.settle()

    expect(made.asks).toEqual([])
    expect(serverRuns(made).map(args => args[0])).toEqual(['stop'])
    expect(await lines(ui)).toEqual([LINE, "Apogee's page is not running. Start runs it on 127.0.0.1 for this binary.", "Apogee's page stopped; 2 open tabs lost it.", SETTING])
    expect(await buttons(ui)).toEqual([{ key: 'web:start', label: 'Start' }])
    expect(await link(ui)).toEqual([])
    await ui.unmount()
  })

  test(`with none running the glance offers Start, which starts the server and opens it (${surface})`, async ($, on) => {
    const made = glanceMachine(on)
    await openedPane(made, $)
    const ui = await mountPane($, surface)

    expect(await lines(ui)).toEqual([LINE, "Apogee's page is not running. Start runs it on 127.0.0.1 for this binary.", SETTING])
    await ui.press({ key: 'web:start' })
    await made.clock.settle()

    expect(serverRuns(made).map(args => args[0])).toEqual(['start'])
    expect(opened(made)).toEqual([[OPEN, URL]])
    expect((await lines(ui)).slice(1, 3)).toEqual([`Apogee's page is running, since ${stamp(made.clock.now()).replace('T', ' ').slice(0, 16)} UTC.`, 'Tabs: 0'])
    expect((await lines(ui)).at(-2)).toBe('Opened in your browser.')
    expect((await buttons(ui)).map(one => one.label)).toEqual(['Open', 'Copy link', 'Stop'])
    await ui.unmount()
  })

  test(`with no Python on the ladder, Start says each place tried with its answer, and Start stays (${surface})`, async ($, on) => {
    const made = glanceMachine(on, { homebrew: null, programs: { [SYSTEM]: () => ({ stdout: '3.8.9\n' }), [XCODE_SELECT]: () => ({ stdout: '/Library/Developer/CommandLineTools\n' }) } })
    await openedPane(made, $)
    const ui = await mountPane($, surface)

    await ui.press({ key: 'web:start' })
    await made.clock.settle()

    expect((await lines(ui)).slice(0, 5)).toEqual([
      LINE,
      "Apogee's page could not start: no Python 3.9 or later was found. Install Python 3.9 or later, or set the python option to one. The rest of the mod works without it.",
      'the python option: not set',
      '/opt/homebrew/bin/python3: not found',
      '/usr/bin/python3: 3.8.9, older than 3.9',
    ])
    expect(await buttons(ui)).toEqual([{ key: 'web:start', label: 'Start' }])
    await ui.unmount()
  })
}

test('a heartbeat 30 s old is running; 31 s old is said as not running, with Start', async ($, on) => {
  const made = glanceMachine(on)
  serving(made, 30_000)
  await openedPane(made, $)
  const ui = await mountPane($, 'terminal')
  const fresh = (await lines(ui))[1]

  serving(made, 16_000)
  await made.clock.advance(15_000)

  expect(fresh).toMatch(/^Apogee's page is running, since /)
  expect((await lines(ui))[1]).toBe("Apogee's page is not running: its server was last heard from 31 s ago. Start runs it again.")
  expect(await buttons(ui)).toEqual([{ key: 'web:start', label: 'Start' }])
  await ui.unmount()
})

test('the glance reads web.json at the open and every 15 s while shown; hidden it reads nothing; closed its poll ends', async ($, on) => {
  const made = glanceMachine(on)
  serving(made)
  await openedPane(made, $)
  const atOpen = made.reads.filter(path => path === STATE_PATH).length

  await made.clock.advance(14_999)
  const before = made.reads.length
  await made.clock.advance(1)
  const onTick = made.reads.length - before
  for (const pane of made.panes) pane.isShown = false
  await made.clock.advance(15_000)
  const hidden = made.reads.length
  made.panes = []
  await made.clock.advance(15_000)
  await made.clock.advance(15_000)

  expect([atOpen, onTick]).toEqual([1, 1])
  expect(made.reads.length).toBe(hidden)
  expect(new Set(made.reads)).toEqual(new Set([STATE_PATH]))
})

test("a server another binary runs is said with what it drives; the glance offers Stop alone", async ($, on) => {
  const made = glanceMachine(on)
  const now = made.clock.now()
  made.files[STATE_PATH] = webJson({ binary: `${BIN}/apogee-dev`, channel: 'dev', startedAt: stamp(now), heartbeatAt: stamp(now) })
  await openedPane(made, $)
  const ui = await mountPane($, 'desktop')

  expect((await lines(ui))[1]).toBe(`Apogee's page is running for ${BIN}/apogee-dev (dev channel), not this session's ${RELEASE_BINARY}: Stop it, then Start.`)
  expect(await buttons(ui)).toEqual([{ key: 'web:stop', label: 'Stop' }])
  await ui.unmount()
})

test('a Copy link the surface refuses is said, with what to do instead', async ($, on) => {
  const made = glanceMachine(on, { copyRefusal: 'no-clipboard' })
  serving(made)
  await openedPane(made, $)
  const ui = await mountPane($, 'terminal')

  await ui.press({ key: 'web:copy' })
  await made.clock.settle()

  expect((await lines(ui)).at(-2)).toBe('The link could not be copied (no-clipboard): Open it, or run /apogee web for the link.')
  await ui.unmount()
})

test('where there is no opener (wsl) Open is not offered, and Copy link is', async ($, on) => {
  const made = glanceMachine(on, { platform: 'wsl' })
  serving(made)
  await openedPane(made, $)
  const ui = await mountPane($, 'terminal')

  expect(await buttons(ui)).toEqual([
    { key: 'web:copy', label: 'Copy link' },
    { key: 'web:stop', label: 'Stop' },
  ])
  await ui.unmount()
})

test('on Windows the glance says the browser UI needs macOS or Linux, and the pane is the detailed one', async ($, on) => {
  const made = glanceMachine(on, { platform: 'windows' })
  await openedPane(made, $)
  const ui = await mountPane($, 'desktop')

  const drawn = await lines(ui)
  expect(drawn.slice(0, 3)).toEqual(["Apogee's page needs macOS or Linux, so this pane is the detailed one.", 'Apogee 0.1.9 · release channel', 'Backends and models'])
  expect((await buttons(ui)).some(one => (one.key ?? '').startsWith('web:'))).toBe(false)
  await ui.unmount()
})

test('the widget is the same line in either mode: the glance', async ($, on) => {
  const made = glanceMachine(on)
  serving(made)
  await openedPane(made, $)

  const ui = await mountPane($, 'desktop', 'widget')

  expect(await lines(ui)).toEqual([LINE])
  expect(await buttons(ui)).toEqual([])
  await ui.unmount()
})

test('the widget is the same line in either mode: detailed', DETAILED, async ($, on) => {
  const made = glanceMachine(on)
  await openedPane(made, $)

  const ui = await mountPane($, 'desktop', 'widget')

  expect(await lines(ui)).toEqual([LINE])
  await ui.unmount()
})

test('with the pane option detailed the pane is the one it was, and the state file is never read', DETAILED, async ($, on) => {
  const made = glanceMachine(on)
  serving(made)
  await openedPane(made, $)
  await made.clock.advance(15_000)

  const ui = await mountPane($, 'terminal')

  expect((await lines(ui)).slice(0, 2)).toEqual(['Apogee 0.1.9 · release channel', 'Backends and models'])
  expect(made.reads).toEqual([])
  await ui.unmount()
})
