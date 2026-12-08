// The browser UI's decisions (since 3d): the mod is its launcher, never its
// client. It starts the server by running its `main.py`, learns its state by
// reading `web.json` (never over HTTP: `$.http` is no layer's), and hands the
// browser the link by the platform's opener or the clipboard. Business
// decides: alive (a heartbeat at most 30 s old), reuse or start, the refusal
// of a server another binary runs, which platforms have the page and the
// opener, the link from the port and the token, and the glance's poll (every
// 15 s while the pane is shown, the pane's rule).
import type { EngineInterface, Timer } from 'claude-code'

import type { ApogeePlatform, ApogeePython, ApogeePythonTried, ApogeeWebServer, ApogeeWebState } from '../../../types'
import { decodeWebState } from '../../data/documents/web'
import type { WebStateFile } from '../../data/documents/web'
import { readWebState, recordPlatform, recordPython, recordSaid, recordServer, recordStarting } from '../../data/state/web'
import type { DiscoveryOptions } from '../../infrastructure/discovery/discovery'
import { after, every, now } from '../../infrastructure/timer/timer'
import { findPython } from '../../infrastructure/web/python'
import { dataFolder, openUrl, openerOf, platformOf, readStateFile, startServer, stopServer } from '../../infrastructure/web/server'
import type { FoundBinary } from '../client/client'
import { PANE_POLL_MS } from '../pane/pane'
import type { PaneVisibility } from '../pane/pane'

/** A heartbeat older than this is a server gone (3a writes one every 10 s). */
export const ALIVE_MS = 30_000

/** How often the glance reads the state file while the pane is shown: the pane's own poll. */
export const WEB_POLL_MS = PANE_POLL_MS

/** The one host the server listens on. */
export const WEB_HOST = '127.0.0.1'

/** The launch link: `/open` with the token, which the page exchanges for its cookie (3a). */
export function urlOf(file: Pick<WebStateFile, 'port' | 'token'>): string {
  return `http://${WEB_HOST}:${file.port}/open?token=${encodeURIComponent(file.token)}`
}

/** Whether a heartbeat at `heartbeatAt` is at most ALIVE_MS old at `at`. */
export function isAlive(heartbeatAt: string, at: number): boolean {
  const beat = Date.parse(heartbeatAt)

  return !Number.isNaN(beat) && at - beat <= ALIVE_MS
}

/** Whether the browser UI runs here at all: its server needs a fork, so not on Windows (3a). */
export function hasBrowserUi(platform: ApogeePlatform | undefined): boolean {
  return platform !== 'windows'
}

/** Whether Open is offered: the platform has an opener (macOS's `open`, Linux's `xdg-open`). */
export function canOpen(platform: ApogeePlatform | undefined): boolean {
  return platform !== undefined && openerOf(platform) !== undefined
}

/**
 * The channel the server is started for: the binary's own when it says
 * `release` or `dev`, else the `channel` option's. The server checks the
 * binary says it (3a), so dev never drives production.
 */
export function channelFor(binary: FoundBinary, discovery: DiscoveryOptions): 'release' | 'dev' {
  return binary.channel === 'release' || binary.channel === 'dev' ? binary.channel : discovery.channel
}

/** Whether the server named in the state file drives `binary` on `channel`. */
export function drives(server: ApogeeWebServer, binary: FoundBinary, channel: string): boolean {
  return server.binary.path === binary.path && server.binary.channel === channel
}

/** The browser UI's state as kept, and the time now: what the glance draws. */
export type WebShown = { web: ApogeeWebState; at: number }

/** The browser UI's state as kept, with the time now. */
export async function shownWeb($: EngineInterface): Promise<WebShown> {
  return { web: await readWebState($), at: await now($) }
}

/** Reads the platform and the state file again, each kept: what the glance's open, poll and every start or stop do. */
export async function readWeb($: EngineInterface): Promise<ApogeeWebState> {
  const platform = await platformOf($)
  await recordPlatform($, platform)
  const data = await dataFolder($)
  const at = await now($)
  if (data.kind === 'refused') {
    await recordServer($, { kind: 'unreadable', reason: `no data folder: ${data.reason}` }, at)

    return readWebState($)
  }
  const text = await readStateFile($, data.path)
  if (text.kind === 'none') await recordServer($, { kind: 'none' }, at)
  else if (text.kind === 'unreadable') await recordServer($, { kind: 'unreadable', reason: text.reason }, at)
  else {
    const decoded = decodeWebState(text.text)
    if (decoded.kind === 'unreadable') await recordServer($, { kind: 'unreadable', reason: `web.json is no state: ${decoded.reason}` }, at)
    else {
      const server = serverOf(decoded.value)
      await recordServer($, isAlive(server.heartbeatAt, at) ? { kind: 'running', server } : { kind: 'stale', server }, at)
    }
  }

  return readWebState($)
}

/** Reads the state file later, from a timer: one that cannot finish has nobody to tell. */
export function readWebLater($: EngineInterface): void {
  readWeb($).catch(() => undefined)
}

/** How a launch ended (`/apogee web`, the glance's Start). */
export type Launch =
  | { kind: 'unsupported' }
  | { kind: 'no-python'; tried: ApogeePythonTried[] }
  | { kind: 'no-data'; reason: string }
  | { kind: 'other-binary'; server: ApogeeWebServer }
  | { kind: 'failed'; said: string; exitCode?: number }
  | { kind: 'running'; server: ApogeeWebServer; isReused: boolean; opened: Opened }

/** How the link was handed to the browser. */
export type Opened = { kind: 'opened' } | { kind: 'no-opener' } | { kind: 'failed'; reason: string }

/**
 * `/apogee web` and Start: the Python found, the server started for the
 * session's binary (or the one running reused, `main.py` deciding under its
 * lock), its state read for the link, and the link opened. A server another
 * binary runs is never replaced: said, with stop as the way. The dispatch
 * waits on nothing past `start`'s own return.
 */
export async function launchWeb($: EngineInterface, binary: FoundBinary, discovery: DiscoveryOptions, option: string | undefined): Promise<Launch> {
  const ready = await readied($, option)
  if (ready.kind !== 'ready') return ready
  const channel = channelFor(binary, discovery)
  const before = await readWeb($)
  if (before.server?.kind === 'running' && !drives(before.server.server, binary, channel)) {
    return { kind: 'other-binary', server: before.server.server }
  }
  await recordStarting($, true)
  let started
  try {
    started = await startServer($, ready.python, { binary: binary.path, channel, data: ready.data })
  } finally {
    await recordStarting($, false)
  }
  const afterwards = await readWeb($)
  if (started.kind === 'refused') {
    if (afterwards.server?.kind === 'running' && !drives(afterwards.server.server, binary, channel)) return { kind: 'other-binary', server: afterwards.server.server }

    return started.exitCode === undefined ? { kind: 'failed', said: started.said } : { kind: 'failed', said: started.said, exitCode: started.exitCode }
  }
  if (afterwards.server?.kind !== 'running') {
    const why = afterwards.server?.kind === 'unreadable' ? afterwards.server.reason : afterwards.server?.kind === 'stale' ? 'its heartbeat is stale' : 'web.json is not there'

    return { kind: 'failed', said: `the server started, but its state could not be read: ${why}` }
  }
  const server = afterwards.server.server

  return { kind: 'running', server, isReused: started.isReused, opened: await openUrl($, ready.platform, server.url) }
}

/** How an Open ended: the link handed over, no server running to open, or the opener's answer. */
export type OpenDone = Opened | { kind: 'not-running' }

/** The glance's Open: the running server's link, read afresh, handed to the opener. */
export async function openWeb($: EngineInterface): Promise<OpenDone> {
  const web = await readWeb($)
  if (web.server?.kind !== 'running') return { kind: 'not-running' }

  return openUrl($, web.platform ?? 'unknown', web.server.server.url)
}

/** How a stop ended. */
export type Stop =
  | { kind: 'unsupported' }
  | { kind: 'no-python'; tried: ApogeePythonTried[] }
  | { kind: 'no-data'; reason: string }
  | { kind: 'stopped'; tabs?: number }
  | { kind: 'none-running' }
  | { kind: 'failed'; said: string; exitCode?: number }

/** `/apogee web stop` and Stop: `main.py stop`, with how many tabs it closes, and the state read again. Nothing is asked: no store changes. */
export async function stopWeb($: EngineInterface, option: string | undefined): Promise<Stop> {
  const ready = await readied($, option)
  if (ready.kind !== 'ready') return ready
  const before = await readWeb($)
  const tabs = before.server?.kind === 'running' ? before.server.server.tabs : undefined
  const stopped = await stopServer($, ready.python, ready.data)
  await readWeb($)
  if (stopped.kind === 'refused') return stopped.exitCode === undefined ? { kind: 'failed', said: stopped.said } : { kind: 'failed', said: stopped.said, exitCode: stopped.exitCode }
  if (stopped.kind === 'none-running') return { kind: 'none-running' }

  return tabs === undefined ? { kind: 'stopped' } : { kind: 'stopped', tabs }
}

/** Keeps what the glance says of the last start, stop, Open or Copy link. */
export async function noteWeb($: EngineInterface, said: string | undefined): Promise<void> {
  await recordSaid($, said)
}

/** This copy's poll of the state file. */
let polling: Timer | undefined

/**
 * Reads the state file now, then every WEB_POLL_MS while `look` says the
 * pane is shown: a hidden tick reads nothing, a closed one ends the poll
 * (the pane's rule). A poll this copy started before is ended.
 */
export function startWebPoll($: EngineInterface, look: () => Promise<PaneVisibility>): void {
  polling?.cancel()
  let isReading = false
  const first = after($, 0, () => readWebLater($))
  const tick = async (): Promise<void> => {
    if (isReading) return
    const seen = await look()
    if (seen === 'closed') {
      poll.cancel()

      return
    }
    if (seen === 'hidden') return
    isReading = true
    try {
      await readWeb($)
    } finally {
      isReading = false
    }
  }
  const ticks = every($, WEB_POLL_MS, () => void tick().catch(() => undefined))
  const poll: Timer = {
    cancel: () => {
      first.cancel()
      ticks.cancel()
      if (polling === poll) polling = undefined
    },
  }
  polling = poll
}

/** What a start or stop needs first: a platform with the page, a Python, the data folder. */
async function readied(
  $: EngineInterface,
  option: string | undefined,
): Promise<{ kind: 'ready'; platform: ApogeePlatform; python: string; data: string } | { kind: 'unsupported' } | { kind: 'no-python'; tried: ApogeePythonTried[] } | { kind: 'no-data'; reason: string }> {
  const platform = await platformOf($)
  await recordPlatform($, platform)
  if (!hasBrowserUi(platform)) return { kind: 'unsupported' }
  const python = await pythonOf($, option, platform)
  if (python.kind === 'none') return { kind: 'no-python', tried: python.tried }
  const data = await dataFolder($)
  if (data.kind === 'refused') return { kind: 'no-data', reason: data.reason }

  return { kind: 'ready', platform, python: python.path, data: data.path }
}

/** The ladder's answer: a Python found is kept for the session; none is looked for again next time. */
async function pythonOf($: EngineInterface, option: string | undefined, platform: ApogeePlatform): Promise<ApogeePython> {
  const kept = (await readWebState($)).python
  if (kept?.kind === 'found') return kept
  const found = await findPython($, option, platform)
  await recordPython($, found)

  return found
}

/** The state file's fields as the glance keeps them: the token only inside the link. */
function serverOf(file: WebStateFile): ApogeeWebServer {
  return {
    port: file.port,
    url: urlOf(file),
    ...(file.pid === undefined ? {} : { pid: file.pid }),
    binary: file.binary,
    ...(file.python === undefined ? {} : { python: file.python }),
    startedAt: file.startedAt,
    heartbeatAt: file.heartbeatAt,
    tabs: file.tabs,
    jobs: file.jobs,
    idleStopSeconds: file.idleStopSeconds,
  }
}
