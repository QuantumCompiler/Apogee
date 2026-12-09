// `/apogee web [stop]` (3d): the mod as the browser UI's launcher. It finds
// a Python by the ladder, starts the server for the session's binary (or
// reuses the one running), opens the link with the platform's opener and
// answers with it; a server another binary runs is never replaced; stop says
// whether one was running. Every answer is the machine's: no real Python,
// server or browser.
import { expect, test } from 'claude-code/testing'

import { apogee } from '../../support/apogee'
import { BIN, PLUGIN_DATA, START } from '../../support/machine'
import { HOMEBREW, OPEN, PORT, RELEASE_BINARY, STATE_PATH, SYSTEM, URL, XCODE_SELECT, opened, serverRuns, stamp, webJson, webMachine } from '../../support/web'

test('/apogee web starts the server for the session binary, opens the link and answers with it; the dispatch waits on start alone', async ($, on) => {
  const made = webMachine(on)
  await $.session.start(START)

  const { text } = await apogee($, 'web')

  const start = made.runs.find(run => run.argv[4] === 'start')
  expect(start?.argv.slice(0, 3)).toEqual([HOMEBREW, '-E', '-s'])
  expect(start?.argv[3]).toMatch(/\/web\/server\/main\.py$/)
  expect(start?.argv.slice(4)).toEqual(['start', '--binary', RELEASE_BINARY, '--channel', 'release', '--data', PLUGIN_DATA])
  expect(start?.init).toEqual({ timeoutMs: 30_000 })
  expect(made.runs.filter(run => run.isSpawned)).toEqual([])
  expect(opened(made)).toEqual([[OPEN, URL]])
  expect(text).toBe(`Apogee's page is running on 127.0.0.1:${PORT}, for ${RELEASE_BINARY} (release channel).\n${URL}\nOpened in your browser.`)
})

test('a live server for the same binary and channel is reused: no second server, the same link', async ($, on) => {
  const made = webMachine(on)
  await $.session.start(START)
  await apogee($, 'web')
  await made.clock.advance(20_000)

  const { text } = await apogee($, 'web')

  expect(serverRuns(made).map(args => args[0])).toEqual(['start', 'start'])
  expect(opened(made)).toEqual([
    [OPEN, URL],
    [OPEN, URL],
  ])
  expect(text).toBe(`Apogee's page was already running on 127.0.0.1:${PORT}, for ${RELEASE_BINARY} (release channel).\n${URL}\nOpened in your browser.`)
})

test('a live server for another binary starts nothing, and says which binary it drives and to stop it first', async ($, on) => {
  const other = `${BIN}/apogee-dev`
  const made = webMachine(on)
  made.files[STATE_PATH] = webJson({ binary: other, channel: 'dev', startedAt: stamp(made.clock.now()), heartbeatAt: stamp(made.clock.now() - 5_000) })
  await $.session.start(START)

  const { text } = await apogee($, 'web')

  expect(serverRuns(made)).toEqual([])
  expect(opened(made)).toEqual([])
  expect(text).toBe(`Apogee's page is running for ${other} (dev channel), not this session's ${RELEASE_BINARY}: nothing was started. Run /apogee web stop first, then /apogee web.`)
})

test("main.py's exit 5 (another binary's server, started between the look and the start) is said the same way", async ($, on) => {
  const other = `${BIN}/apogee-test`
  const made = webMachine(on, {
    turn: verb => {
      if (verb !== 'start') return undefined
      made.files[STATE_PATH] = webJson({ binary: other, startedAt: stamp(made.clock.now()), heartbeatAt: stamp(made.clock.now()) })

      return { exitCode: 5, stderr: `web: a web server for ${other} (release) is running: stop it first (main.py stop --data ${PLUGIN_DATA})\n` }
    },
  })
  await $.session.start(START)

  const { text } = await apogee($, 'web')

  expect(text).toBe(`Apogee's page is running for ${other} (release channel), not this session's ${RELEASE_BINARY}: nothing was started. Run /apogee web stop first, then /apogee web.`)
  expect(opened(made)).toEqual([])
})

test("main.py's other refusals are said in its words, with its status: the binary refused (4), the Python too old (3)", async ($, on) => {
  const refusals: Record<string, { exitCode: number; stderr: string }> = {
    four: { exitCode: 4, stderr: `web: ${RELEASE_BINARY} says channel: dev, not the release channel the server was asked to drive\n` },
    three: { exitCode: 3, stderr: 'web: the Apogee web server needs Python 3.9 or newer; this is Python 3.8.10\n' },
  }
  let which = 'four'
  const made = webMachine(on, { turn: verb => (verb === 'start' ? refusals[which] : undefined) })
  await $.session.start(START)

  const four = (await apogee($, 'web')).text
  which = 'three'
  const three = (await apogee($, 'web')).text

  expect(four).toBe(`Apogee's page could not start: ${RELEASE_BINARY} says channel: dev, not the release channel the server was asked to drive (main.py exited with status 4)`)
  expect(three).toBe("Apogee's page could not start: the Apogee web server needs Python 3.9 or newer; this is Python 3.8.10 (main.py exited with status 3)")
  expect(opened(made)).toEqual([])
})

test('/apogee web stop runs main.py stop and says a server was running, with the tabs it closes', async ($, on) => {
  const made = webMachine(on)
  await $.session.start(START)
  await apogee($, 'web')
  made.files[STATE_PATH] = webJson({ startedAt: stamp(made.clock.now()), heartbeatAt: stamp(made.clock.now()), tabs: 2 })

  const { text } = await apogee($, 'web stop')

  expect(serverRuns(made).at(-1)).toEqual(['stop', '--data', PLUGIN_DATA])
  expect(made.files[STATE_PATH]).toBeUndefined()
  expect(text).toBe("Apogee's page stopped; 2 open tabs lost it.")
})

test('/apogee web stop with none running says so', async ($, on) => {
  const made = webMachine(on)
  await $.session.start(START)

  const { text } = await apogee($, 'web stop')

  expect(serverRuns(made)).toEqual([['stop', '--data', PLUGIN_DATA]])
  expect(text).toBe('No Apogee page was running.')
})

test('with no Python 3.9 or later on the ladder, each place tried is said with its answer and what to do; the rest of the mod works', async ($, on) => {
  const made = webMachine(on, {
    homebrew: null,
    programs: { [SYSTEM]: (args: readonly string[]) => (args[0] === '-E' ? { stdout: '3.8.9\n' } : undefined), [XCODE_SELECT]: () => ({ stdout: '/Library/Developer/CommandLineTools\n' }) },
  })
  await $.session.start(START)

  const web = (await apogee($, 'web')).text
  const stop = (await apogee($, 'web stop')).text
  const overview = (await apogee($)).text

  const said = [
    "Apogee's page could not start: no Python 3.9 or later was found.",
    '  the python option: not set',
    '  /opt/homebrew/bin/python3: not found',
    '  /usr/bin/python3: 3.8.9, older than 3.9',
    'Install Python 3.9 or later, or set the python option to one. The rest of the mod works without it.',
  ].join('\n')
  expect(web).toBe(said)
  expect(stop).toBe(said)
  expect(serverRuns(made)).toEqual([])
  expect(overview).toContain('/apogee web stop')
})

test('/apogee web on Windows says the browser UI needs macOS or Linux, and runs nothing', async ($, on) => {
  const made = webMachine(on, { platform: 'windows' })
  await $.session.start(START)
  const before = made.runs.length

  const { text } = await apogee($, 'web')

  expect(text).toBe("Apogee's page needs macOS or Linux: its server runs only there. The rest of the mod works here.")
  expect(made.runs.length).toBe(before)
})

test('/apogee web with words after it is refused with the usage', async ($, on) => {
  const made = webMachine(on)
  await $.session.start(START)

  const { text } = await apogee($, 'web open')

  expect((text ?? '').split('\n')[0]).toBe('web takes nothing, or stop: /apogee web, /apogee web stop.')
  expect(serverRuns(made)).toEqual([])
})
