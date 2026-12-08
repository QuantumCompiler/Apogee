// The browser UI's server as the mod reaches it (since 3d): never over HTTP
// (`$.http` is no layer's), only by running its `main.py` through the runner
// and reading its state file through `$.fs`. `start` returns once the server
// has detached (3a's double fork), so nothing the mod runs holds it; `stop`
// ends it. The page is handed to the browser by the platform's opener.
import type { EngineInterface } from 'claude-code'

import type { ApogeePlatform } from '../../../types'
import { lastLine, runProgram } from '../runner/runner'
import type { Ran } from '../runner/runner'

/** The server's entry, under the plugin's own folder. */
export const MAIN_PY = 'web/server/main.py'

/** Its state file in the data folder (3a's `web.json`, 0600, holding the launch token). */
export const STATE_FILE = 'web.json'

/** How the server's Python is run: isolated from the person's environment and site packages (3a). */
export const PYTHON_FLAGS: readonly string[] = ['-E', '-s']

/** How long `start` may take: its `version` check (10 s) and its wait for the server's word (10 s), with room. */
export const SERVER_TIMEOUT_MS = 30_000

/** How long the opener may take to hand the link over. */
export const OPENER_TIMEOUT_MS = 10_000

/** `main.py`'s exit statuses (3a). */
export const EXIT = { done: 0, failed: 1, usage: 2, pythonTooOld: 3, binaryRefused: 4, otherBinary: 5 } as const

/** What the server is started for: discovery's binary, its channel, and the plugin's data folder. */
export type ServerFor = { binary: string; channel: 'release' | 'dev'; data: string }

/** How a start ended: the server running (started now, or reused), or refused with `main.py`'s words and status. */
export type Started = { kind: 'started'; isReused: boolean } | { kind: 'refused'; said: string; exitCode?: number }

/** How a stop ended: one stopped, none running, or refused with its words. */
export type Stopped = { kind: 'stopped' } | { kind: 'none-running' } | { kind: 'refused'; said: string; exitCode?: number }

/** The state file's text, none there, or why it could not be read. */
export type StateText = { kind: 'text'; text: string } | { kind: 'none' } | { kind: 'unreadable'; reason: string }

/** The plugin's data folder (`CLAUDE_PLUGIN_DATA`, from `$.process.hookEnv()`), or why there is none. */
export async function dataFolder($: EngineInterface): Promise<{ kind: 'folder'; path: string } | { kind: 'refused'; reason: string }> {
  try {
    const folder = (await $.process.hookEnv()).CLAUDE_PLUGIN_DATA ?? ''

    return folder === '' ? { kind: 'refused', reason: 'the engine named no data folder (CLAUDE_PLUGIN_DATA)' } : { kind: 'folder', path: folder }
  } catch (error) {
    return { kind: 'refused', reason: reasonOf(error) }
  }
}

/** `main.py`'s path in this copy of the plugin. */
export function mainPy($: EngineInterface): string {
  return `${$.plugin.root}/${MAIN_PY}`
}

/** `<python> -E -s main.py start ...`: the server started for `what`, or the one running reused. */
export async function startServer($: EngineInterface, python: string, what: ServerFor): Promise<Started> {
  const ran = await runProgram($, python, [...PYTHON_FLAGS, mainPy($), 'start', '--binary', what.binary, '--channel', what.channel, '--data', what.data], {
    timeoutMs: SERVER_TIMEOUT_MS,
  })
  if (ran.kind === 'refused') return { kind: 'refused', said: `could not run: ${ran.reason}` }
  if (ran.exitCode !== EXIT.done) return { kind: 'refused', said: saidBy(ran), exitCode: ran.exitCode }
  // start prints its state as one JSON line, the token left out, with "reused".
  const isReused = /"reused":\s*true/.test(lastLine(ran.stdout) ?? '')

  return { kind: 'started', isReused }
}

/** `<python> -E -s main.py stop --data <data>`: the server ended, or none was running. */
export async function stopServer($: EngineInterface, python: string, data: string): Promise<Stopped> {
  const ran = await runProgram($, python, [...PYTHON_FLAGS, mainPy($), 'stop', '--data', data], { timeoutMs: SERVER_TIMEOUT_MS })
  if (ran.kind === 'refused') return { kind: 'refused', said: `could not run: ${ran.reason}` }
  if (ran.exitCode !== EXIT.done) return { kind: 'refused', said: saidBy(ran), exitCode: ran.exitCode }

  return (lastLine(ran.stdout) ?? '').startsWith('no web server') ? { kind: 'none-running' } : { kind: 'stopped' }
}

/** The state file's text: `<data>/web.json` read through `$.fs`, or none there. */
export async function readStateFile($: EngineInterface, data: string): Promise<StateText> {
  const path = `${data}/${STATE_FILE}`
  try {
    if (!(await $.fs.exists(path))) return { kind: 'none' }
    const text = await $.fs.read(path)

    return typeof text === 'string' ? { kind: 'text', text } : { kind: 'unreadable', reason: 'it was read as bytes' }
  } catch (error) {
    return { kind: 'unreadable', reason: reasonOf(error) }
  }
}

/** The platform the engine runs on; a hosted session's is the server's, not the person's, so it has none of the person's. */
export async function platformOf($: EngineInterface): Promise<ApogeePlatform> {
  try {
    const info = await $.session.info()

    return info.isHosted === true ? 'unknown' : (info.platform ?? 'unknown')
  } catch {
    return 'unknown'
  }
}

/** The platform's opener: `open` on macOS, `xdg-open` on Linux, none elsewhere. */
export function openerOf(platform: ApogeePlatform): string | undefined {
  if (platform === 'macos') return '/usr/bin/open'
  if (platform === 'linux') return 'xdg-open'

  return undefined
}

/** Hands `url` to the platform's opener: opened, no opener here, or why it failed. */
export async function openUrl($: EngineInterface, platform: ApogeePlatform, url: string): Promise<{ kind: 'opened' } | { kind: 'no-opener' } | { kind: 'failed'; reason: string }> {
  const opener = openerOf(platform)
  if (opener === undefined) return { kind: 'no-opener' }
  const ran = await runProgram($, opener, [url], { timeoutMs: OPENER_TIMEOUT_MS })
  if (ran.kind === 'refused') return { kind: 'failed', reason: `${opener} could not run: ${ran.reason}` }
  if (ran.exitCode !== 0) return { kind: 'failed', reason: `${opener} exited with status ${ran.exitCode}${suffix(lastLine(ran.stderr))}` }

  return { kind: 'opened' }
}

/** What `main.py` said last on stderr, its `web: ` prefix dropped, or its status alone. */
function saidBy(ran: Extract<Ran, { kind: 'ran' }>): string {
  const said = lastLine(ran.stderr)?.replace(/^web: /, '')

  return said === undefined || said === '' ? `main.py exited with status ${ran.exitCode}` : said
}

function suffix(said: string | undefined): string {
  return said === undefined ? '' : `: ${said}`
}

function reasonOf(error: unknown): string {
  return error instanceof Error ? error.message : String(error)
}
