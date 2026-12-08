// The browser UI's world beneath the mod (since 3d): a Python on the ladder,
// the web server's main.py answering start and stop as 3a's does, and its
// state file `web.json` in the plugin's data folder. The shapes are recorded
// from the real server (2026-12-08: `/usr/bin/python3 -E -s
// web/server/main.py start|stop` driving the branch build, `apogee 0.2.4
// (1ddeb899, 2026-12-08, macos-arm64)`, in a throwaway home and data folder,
// on loopback, stopped after), the paths rewritten to the machine's and the
// token replaced. No real Python, server or browser is run by a test.
import type { On } from 'claude-code'

import { BIN, PLUGIN_DATA, RELEASE_VERSION, machine } from './machine'
import type { Answer, Machine, Script, World } from './machine'

export const HOMEBREW = '/opt/homebrew/bin/python3'
export const SYSTEM = '/usr/bin/python3'
export const XCODE_SELECT = '/usr/bin/xcode-select'
export const OPEN = '/usr/bin/open'
export const XDG_OPEN = 'xdg-open'
export const RELEASE_BINARY = `${BIN}/apogee`

/** The probe the ladder runs on each python3 (python.ts's PROBE_ARGS). */
export const PROBE = ['-E', '-s', '-c', "import sys; print('%d.%d.%d' % sys.version_info[:3])"]

/** The state file in the data folder the machine names. */
export const STATE_PATH = `${PLUGIN_DATA}/web.json`

/** A launch token in token_urlsafe(32)'s shape (the recorded one replaced). */
export const TOKEN = 'k3Vb0n1-QxTzR8yWm2cJp5uHd7gLs9aEf4oNi6tBvXw'

/** The recorded port. */
export const PORT = 49843

/** The launch link for TOKEN at PORT. */
export const URL = `http://127.0.0.1:${PORT}/open?token=${TOKEN}`

/** The machine's clock as 3a stamps it: ISO 8601 UTC to the second. */
export function stamp(ms: number): string {
  return new Date(ms).toISOString().replace(/\.\d{3}Z$/, 'Z')
}

/** What a server's state names. */
export type Serving = { binary?: string; channel?: string; version?: string; startedAt: string; heartbeatAt: string; tabs?: number; jobs?: number; port?: number; token?: string }

/** `web.json` as 3a writes it (httpd.py's state(), json.dumps with sort_keys), as recorded. */
export function webJson(serving: Serving): string {
  return `${JSON.stringify({
    binary: { channel: serving.channel ?? 'release', path: serving.binary ?? RELEASE_BINARY, version: serving.version ?? 'apogee 0.1.9 (7072bdf, 2026-10-19, macos-arm64)' },
    heartbeat_at: serving.heartbeatAt,
    host: '127.0.0.1',
    idle_stop_seconds: 1800,
    jobs: serving.jobs ?? 0,
    pid: 99301,
    port: serving.port ?? PORT,
    python: { path: '/Applications/Xcode.app/Contents/Developer/usr/bin/python3', version: '3.9.6' },
    shape: 'web-1',
    started_at: serving.startedAt,
    tabs: serving.tabs ?? 0,
    token: serving.token ?? TOKEN,
  })}\n`
}

/** `start`'s one line: the state without its token, and `reused` (as recorded). */
function startLine(state: string, isReused: boolean): string {
  const { token: _, ...shown } = JSON.parse(state) as Record<string, unknown>

  return `${JSON.stringify({ ...shown, reused: isReused })}\n`
}

/** What main.py is asked to answer instead of serving, by verb. */
export type ServerTurn = (verb: string, args: readonly string[]) => Answer | undefined

/**
 * main.py as 3a's behaves, over the machine's files and clock: `start`
 * reuses a live server (heartbeat at most 30 s old) for the same binary and
 * channel, refuses one for another with exit 5 and its recorded words, or
 * writes a fresh state; `stop` removes the state and says so, or says none
 * was running. `turn` answers first, for a test that wants another answer.
 */
export function mainPy(made: () => Machine, turn?: ServerTurn): Script {
  return args => {
    const [verb, ...rest] = args
    const answered = turn?.(verb ?? '', rest)
    if (answered !== undefined) return answered
    const option = (name: string): string => rest[rest.indexOf(name) + 1] ?? ''
    const machine = made()
    const now = machine.clock.now()
    const data = option('--data')
    const path = `${data}/web.json`
    const current = machine.files[path]
    const live = current !== undefined && now - Date.parse((JSON.parse(current) as { heartbeat_at: string }).heartbeat_at) <= 30_000
    if (verb === 'start') {
      if (live) {
        const running = JSON.parse(current) as { binary: { path: string; channel: string } }
        if (running.binary.path === option('--binary') && running.binary.channel === option('--channel')) return { stdout: startLine(current, true) }

        return { exitCode: 5, stderr: `web: a web server for ${running.binary.path} (${running.binary.channel}) is running: stop it first (main.py stop --data ${data})\n` }
      }
      const fresh = webJson({ binary: option('--binary'), channel: option('--channel'), startedAt: stamp(now), heartbeatAt: stamp(now) })
      machine.files[path] = fresh

      return { stdout: startLine(fresh, false) }
    }
    if (verb === 'stop') {
      if (current === undefined) return { stdout: 'no web server was running\n' }
      delete machine.files[path]

      return { stdout: live ? 'the web server stopped (pid 99301)\n' : 'no web server was running (its stale state was removed)\n' }
    }

    return undefined
  }
}

/** A python3 answering the probe with `version`, and main.py by `server`. */
export function python(version: string, server?: Script): Script {
  return (args, init) => {
    if (args.join('\u0000') === PROBE.join('\u0000')) return { stdout: `${version}\n` }
    if (args[0] === '-E' && args[1] === '-s' && (args[2] ?? '').endsWith('/web/server/main.py')) return server?.(args.slice(3), init)

    return undefined
  }
}

/** The opener: it takes any link and exits 0. */
export const opens: Script = () => ({ exitCode: 0 })

/** xcode-select -p with the Command Line Tools (or Xcode) there. */
export const toolsThere: Script = args => (args.join(' ') === '-p' ? { stdout: '/Applications/Xcode.app/Contents/Developer\n' } : undefined)

/** Every run of main.py, as its verb and arguments. */
export function serverRuns(made: Machine): string[][] {
  return made.runs.filter(run => (run.argv[3] ?? '').endsWith('/web/server/main.py')).map(run => run.argv.slice(4))
}

/** Every link handed to an opener. */
export function opened(made: Machine): string[][] {
  return made.runs.filter(run => run.argv[0] === OPEN || run.argv[0] === XDG_OPEN).map(run => [...run.argv])
}

/** The release binary as discovery finds it, beside the browser UI's world. */
export const FOUND = { [RELEASE_BINARY]: { stdout: RELEASE_VERSION } }

/**
 * A machine for the browser UI: the release binary found, Homebrew's
 * python3 at `homebrew` (3.14.5 unless said; null: not there) running
 * main.py as 3a's does (`turn` answering first), the system's python3 and
 * xcode-select as given in `programs`, and both openers taking any link.
 */
export function webMachine(on: On, world: World & { homebrew?: string | null; turn?: ServerTurn } = {}): Machine {
  const { homebrew, turn, programs, ...rest } = world
  const made: Machine = machine(on, FOUND, undefined, {
    ...rest,
    programs: {
      ...(homebrew === null ? {} : { [HOMEBREW]: python(homebrew ?? '3.14.5', mainPy(() => made, turn)) }),
      [OPEN]: opens,
      [XDG_OPEN]: opens,
      ...programs,
    },
  })

  return made
}
