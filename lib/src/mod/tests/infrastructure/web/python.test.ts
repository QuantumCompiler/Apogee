// The Python ladder (3d): the python option, then Homebrew's, then the
// system's python3, each looked at and asked its version (isolated, within
// 10 s); the first at 3.9 or later runs the server. Never PATH. On macOS the
// system's is asked only when the Command Line Tools are there.
import { expect, test } from 'claude-code/testing'

import { apogee } from '../../support/apogee'
import { HOME, START } from '../../support/machine'
import type { Machine } from '../../support/machine'
import { HOMEBREW, PROBE, SYSTEM, XCODE_SELECT, mainPy, python, serverRuns, toolsThere, webMachine } from '../../support/web'

/** The probes run, by the python3 asked. */
function probes(made: Machine): string[] {
  return made.runs.filter(run => run.argv.slice(1).join(' ') === PROBE.join(' ')).map(run => run.argv[0] ?? '')
}

/** Which python3 ran main.py start. */
function startedWith(made: Machine): string | undefined {
  return made.runs.find(run => run.argv[4] === 'start')?.argv[0]
}

test('the python option comes first, its ~/ read as the home folder, asked isolated within 10 s', { options: { python: '~/py/bin/python3' } }, async ($, on) => {
  const own = `${HOME}/py/bin/python3`
  let made: Machine
  made = webMachine(on, { programs: { [own]: python('3.12.1', mainPy(() => made)) } })
  await $.session.start(START)

  await apogee($, 'web')

  expect(probes(made)).toEqual([own])
  expect(made.runs.find(run => run.argv[0] === own)?.init).toEqual({ timeoutMs: 10_000 })
  expect(startedWith(made)).toBe(own)
})

test("Homebrew's python3 is next, and the system's is never asked once one is found", async ($, on) => {
  const made = webMachine(on, { programs: { [SYSTEM]: python('3.9.6'), [XCODE_SELECT]: toolsThere } })
  await $.session.start(START)

  await apogee($, 'web')

  expect(probes(made)).toEqual([HOMEBREW])
  expect(made.runs.some(run => run.argv[0] === XCODE_SELECT)).toBe(false)
  expect(startedWith(made)).toBe(HOMEBREW)
})

test("the system's python3 is last; on macOS it is asked only after xcode-select -p exits 0", async ($, on) => {
  let made: Machine
  made = webMachine(on, { homebrew: null, programs: { [SYSTEM]: python('3.9.6', mainPy(() => made)), [XCODE_SELECT]: toolsThere } })
  await $.session.start(START)

  await apogee($, 'web')

  expect(made.runs.filter(run => run.argv[0] === XCODE_SELECT || run.argv[0] === SYSTEM).map(run => run.argv.slice(0, 2))).toEqual([
    [XCODE_SELECT, '-p'],
    [SYSTEM, '-E'],
    [SYSTEM, '-E'],
  ])
  expect(startedWith(made)).toBe(SYSTEM)
})

test("on macOS without the Command Line Tools the system's python3 is never asked: its stub would ask to install them", async ($, on) => {
  const made = webMachine(on, {
    homebrew: null,
    programs: { [SYSTEM]: python('3.9.6'), [XCODE_SELECT]: () => ({ exitCode: 2, stderr: 'xcode-select: error: unable to get active developer directory\n' }) },
  })
  await $.session.start(START)

  const { text } = await apogee($, 'web')

  expect(probes(made)).toEqual([])
  expect(text).toContain(
    '  /usr/bin/python3: not asked: the Command Line Tools are not installed (xcode-select -p exited with status 2), and macOS would ask to install them',
  )
  expect(serverRuns(made)).toEqual([])
})

test('on Linux no xcode-select is run', async ($, on) => {
  let made: Machine
  made = webMachine(on, { platform: 'linux', homebrew: null, programs: { [SYSTEM]: python('3.12.3', mainPy(() => made)) } })
  await $.session.start(START)

  await apogee($, 'web')

  expect(made.runs.some(run => run.argv[0] === XCODE_SELECT)).toBe(false)
  expect(startedWith(made)).toBe(SYSTEM)
})

test('a 3.8 is passed over with its version said; a probe that never answers is passed over at its time', { options: { python: '/opt/old/bin/python3' } }, async ($, on) => {
  const made = webMachine(on, {
    homebrew: null,
    programs: {
      '/opt/old/bin/python3': python('3.8.10'),
      [SYSTEM]: () => ({ refuses: 'timed out after 10000 ms' }),
      [XCODE_SELECT]: toolsThere,
    },
  })
  await $.session.start(START)

  const { text } = await apogee($, 'web')

  expect(made.runs.find(run => run.argv[0] === SYSTEM)?.init).toEqual({ timeoutMs: 10_000 })
  expect(text).toBe(
    [
      "Apogee's page could not start: no Python 3.9 or later was found.",
      '  /opt/old/bin/python3: 3.8.10, older than 3.9',
      '  /opt/homebrew/bin/python3: not found',
      '  /usr/bin/python3: could not run: apogee: $.process.run: timed out after 10000 ms',
      'Install Python 3.9 or later, or set the python option to one. The rest of the mod works without it.',
    ].join('\n'),
  )
})

test('a Python found is kept for the session: a second launch asks no version', async ($, on) => {
  const made = webMachine(on)
  await $.session.start(START)

  await apogee($, 'web')
  await apogee($, 'web stop')
  await apogee($, 'web')

  expect(probes(made)).toEqual([HOMEBREW])
  expect(serverRuns(made).map(args => args[0])).toEqual(['start', 'stop', 'start'])
})

test('none found is looked for again at the next launch, so a Python installed since is found', async ($, on) => {
  let isInstalled = false
  let made: Machine
  made = webMachine(on, { homebrew: null, programs: { [SYSTEM]: (args, init) => (isInstalled ? python('3.9.6', mainPy(() => made))(args, init) : { exitCode: 1 }), [XCODE_SELECT]: toolsThere } })
  await $.session.start(START)

  const first = (await apogee($, 'web')).text
  isInstalled = true
  const second = (await apogee($, 'web')).text

  expect(first).toContain('  /usr/bin/python3: exited with status 1')
  expect(second).toContain("Apogee's page is running")
})
