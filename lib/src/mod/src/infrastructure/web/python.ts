// The Python the browser UI's server runs on (since 3d): a small ladder, as
// discovery looks for the binary, never on PATH (a hooks module has no PATH
// of its own to trust). In order: the plugin's `python` option (a leading
// `~/` is the home folder), Homebrew's `/opt/homebrew/bin/python3`, then the
// system's `/usr/bin/python3`. Each is looked at, then asked its version
// within 10 s; the first at 3.9 or later is taken. On macOS the system's is
// asked only once `xcode-select -p` exits 0: without the Command Line Tools
// it is a stub that asks to install them. Every place passed over is kept
// with what it answered, said when none will do.
import type { EngineInterface } from 'claude-code'

import type { ApogeePlatform, ApogeePython, ApogeePythonTried } from '../../../types'
import { lastLine, runProgram } from '../runner/runner'

/** The places after the option, in order. */
export const HOMEBREW_PYTHON = '/opt/homebrew/bin/python3'
export const SYSTEM_PYTHON = '/usr/bin/python3'

/** What says whether the Command Line Tools are there, before the system's python3 is asked (macOS). */
export const XCODE_SELECT = '/usr/bin/xcode-select'

/** The oldest Python the server runs on: macOS's own /usr/bin/python3 is 3.9.6 (3a's floor). */
export const PYTHON_FLOOR: readonly [number, number] = [3, 9]

/** How long a probe may take before the place is passed over. */
export const PROBE_TIMEOUT_MS = 10_000

/** The probe: isolated (`-E -s`, as the server is run), printing `major.minor.micro`. */
export const PROBE_ARGS: readonly string[] = ['-E', '-s', '-c', "import sys; print('%d.%d.%d' % sys.version_info[:3])"]

/** The option's place as the ladder names it when it is not set. */
export const OPTION_PLACE = 'the python option'

/** Walks the ladder: the first Python at the floor or later, or every place with what it answered. */
export async function findPython($: EngineInterface, option: string | undefined, platform: ApogeePlatform): Promise<ApogeePython> {
  const tried: ApogeePythonTried[] = []
  const places: string[] = []
  if (option === undefined) {
    tried.push({ path: OPTION_PLACE, answered: 'not set' })
  } else if (option.startsWith('~/')) {
    const home = (await $.env.get('HOME')) || undefined
    if (home === undefined) tried.push({ path: option, answered: 'HOME is not set' })
    else places.push(`${home}${option.slice(1)}`)
  } else {
    places.push(option)
  }
  places.push(HOMEBREW_PYTHON, SYSTEM_PYTHON)
  for (const path of places) {
    if (path === SYSTEM_PYTHON && platform === 'macos') {
      const tools = await commandLineTools($)
      if (tools !== undefined) {
        tried.push({ path, answered: tools })
        continue
      }
    }
    const answered = await probe($, path)
    if (typeof answered !== 'string') {
      return { kind: 'found', path, version: answered.version, tried }
    }
    tried.push({ path, answered })
  }

  return { kind: 'none', tried }
}

/** Why the system's python3 is not asked (no Command Line Tools), or undefined when it may be. */
async function commandLineTools($: EngineInterface): Promise<string | undefined> {
  const ran = await runProgram($, XCODE_SELECT, ['-p'], { timeoutMs: PROBE_TIMEOUT_MS })
  if (ran.kind === 'ran' && ran.exitCode === 0) return undefined
  const why = ran.kind === 'refused' ? `xcode-select could not run: ${ran.reason}` : `xcode-select -p exited with status ${ran.exitCode}`

  return `not asked: the Command Line Tools are not installed (${why}), and macOS would ask to install them`
}

/** What the Python at `path` is: its version at the floor or later, or why it was passed over. */
async function probe($: EngineInterface, path: string): Promise<{ version: string } | string> {
  let isThere
  try {
    isThere = await $.fs.exists(path)
  } catch (error) {
    return `could not be looked at: ${error instanceof Error ? error.message : String(error)}`
  }
  if (!isThere) return 'not found'
  const ran = await runProgram($, path, PROBE_ARGS, { timeoutMs: PROBE_TIMEOUT_MS })
  if (ran.kind === 'refused') return `could not run: ${ran.reason}`
  if (ran.exitCode !== 0) {
    const said = lastLine(ran.stderr)

    return `exited with status ${ran.exitCode}${said === undefined ? '' : `: ${said}`}`
  }
  const printed = lastLine(ran.stdout) ?? ''
  const parts = /^(\d+)\.(\d+)\.(\d+)$/.exec(printed)
  if (parts === null) return `printed "${printed}", not a version`
  const [major, minor] = [Number(parts[1]), Number(parts[2])]
  if (major < PYTHON_FLOOR[0] || (major === PYTHON_FLOOR[0] && minor < PYTHON_FLOOR[1])) {
    return `${printed}, older than ${PYTHON_FLOOR.join('.')}`
  }

  return { version: printed }
}
