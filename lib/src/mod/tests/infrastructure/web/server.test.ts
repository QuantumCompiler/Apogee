// The server as the mod reaches it (3d): main.py run through the runner,
// web.json read through $.fs from the plugin's data folder, and the link
// handed to the platform's opener -- open on macOS, xdg-open on Linux, none
// elsewhere. Never HTTP.
import { expect, test } from 'claude-code/testing'

import { apogee } from '../../support/apogee'
import { START } from '../../support/machine'
import { OPEN, STATE_PATH, URL, XDG_OPEN, opened, serverRuns, webMachine } from '../../support/web'

test('on macOS the opener is open, given the link alone within 10 s', async ($, on) => {
  const mac = webMachine(on)
  await $.session.start(START)
  await apogee($, 'web')

  expect(opened(mac)).toEqual([[OPEN, URL]])
  expect(mac.runs.find(run => run.argv[0] === OPEN)?.init).toEqual({ timeoutMs: 10_000 })
})

test('on Linux the opener is xdg-open', async ($, on) => {
  const made = webMachine(on, { platform: 'linux' })
  await $.session.start(START)

  await apogee($, 'web')

  expect(opened(made)).toEqual([[XDG_OPEN, URL]])
})

for (const where of [{ platform: 'wsl' as const }, { platform: 'unknown' as const }, { platform: 'macos' as const, isHosted: true }]) {
  test(`with no opener (${where.platform}${where.isHosted === true ? ', hosted' : ''}) the server starts and the link is given to copy`, async ($, on) => {
    const made = webMachine(on, where)
    await $.session.start(START)

    const { text } = await apogee($, 'web')

    expect(serverRuns(made).map(args => args[0])).toEqual(['start'])
    expect(opened(made)).toEqual([])
    expect(text?.split('\n').slice(1)).toEqual([URL, 'This platform has no opener the mod runs: Copy link, then paste it into your browser.'])
  })
}

test('an opener that fails is said, and the link is still given', async ($, on) => {
  const made = webMachine(on, { programs: { [OPEN]: () => ({ exitCode: 1, stderr: 'LSOpenURLsWithRole() failed with error -10814\n' }) } })
  await $.session.start(START)

  const { text } = await apogee($, 'web')

  expect(opened(made)).toEqual([[OPEN, URL]])
  expect(text?.split('\n').slice(1)).toEqual([
    URL,
    'It could not be opened in your browser (/usr/bin/open exited with status 1: LSOpenURLsWithRole() failed with error -10814): Copy link, then paste it into your browser.',
  ])
})

test('no data folder is said, and nothing is started', async ($, on) => {
  const made = webMachine(on, { pluginData: null })
  await $.session.start(START)

  const { text } = await apogee($, 'web')

  expect(serverRuns(made)).toEqual([])
  expect(text).toBe("Apogee's page could not start: the plugin has no data folder for its state (apogee: $.process.hookEnv: the data folder could not be made).")
})

test('a start whose state file cannot be read afterwards is said, and nothing is opened', async ($, on) => {
  const made = webMachine(on, {
    turn: verb => {
      if (verb !== 'start') return undefined
      made.files[STATE_PATH] = '{"shape": "web-2"}\n'

      return { stdout: '{"reused": false}\n' }
    },
  })
  await $.session.start(START)

  const { text } = await apogee($, 'web')

  expect(opened(made)).toEqual([])
  expect(text).toBe("Apogee's page could not start: the server started, but its state could not be read: web.json is no state: its shape is web-2, not web-1")
})

test('main.py that cannot run at all is said with why', async ($, on) => {
  const made = webMachine(on, { turn: verb => (verb === 'start' ? { refuses: 'spawn EACCES' } : undefined) })
  await $.session.start(START)

  const { text } = await apogee($, 'web')

  expect(opened(made)).toEqual([])
  expect(text).toBe("Apogee's page could not start: could not run: apogee: $.process.run: spawn EACCES")
})
