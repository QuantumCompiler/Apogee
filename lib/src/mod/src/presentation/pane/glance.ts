// The browser UI's words (since 3d; design 2a's PaneGlance, its words and
// layout): what `/apogee web [stop]` answers, and the pane's glance --
// the widget's line, whether Apogee's page runs and since when, its tabs and
// jobs, the binary and channel it drives, the link (its token elided where
// it is shown), Open, Copy link and Stop (Start when none runs), each place
// the Python ladder tried when none would do, and where the detailed pane
// went. Pure: pane.tsx draws these, Business decides.
import type { ApogeePythonTried, ApogeeWebServer } from '../../../types'
import type { FoundBinary } from '../../business/client/client'
import type { PaneShown } from '../../business/pane/pane'
import { canOpen, drives, hasBrowserUi } from '../../business/web/web'
import type { Launch, OpenDone, Stop, WebShown } from '../../business/web/web'
import { count } from '../commands/render'
import { ageText } from '../status/line'
import { glanceText } from './words'

/** What a button of the glance does when pressed. */
export type GlanceAct = 'open' | 'copy' | 'stop' | 'start'

/** One button of the glance. */
export type GlanceButton = { key: GlanceAct; label: string; isPrimary?: true }

/** The glance, as pane.tsx draws it. */
export type GlanceFace = {
  /** The widget's line: what runs and each active version. */
  line: string
  status: string
  tried: ApogeePythonTried[]
  facts: { label: string; value: string }[]
  /** The link as a Markdown link: its text with the token elided, its target whole. */
  link?: { text: string; href: string }
  buttons: GlanceButton[]
  said?: string
  setting: string
}

export const WEB_WORDS = {
  starting: "Starting Apogee's page…",
  reading: "Reading Apogee's page's state…",
  stopped: "Apogee's page is not running. Start runs it on 127.0.0.1 for this binary.",
  noPython: "Apogee's page could not start: no Python 3.9 or later was found.",
  installPython: 'Install Python 3.9 or later, or set the python option to one. The rest of the mod works without it.',
  unsupported: "Apogee's page needs macOS or Linux: its server runs only there. The rest of the mod works here.",
  fallback: "Apogee's page needs macOS or Linux, so this pane is the detailed one.",
  opened: 'Opened in your browser.',
  noOpener: 'This platform has no opener the mod runs: Copy link, then paste it into your browser.',
  copied: 'Copied the link. Paste it into your browser: the page opens and the address bar drops its token.',
  setting: 'The detailed pane, as it was, is kept behind the pane option (detailed) for v0.2.4.',
} as const

/** "since" as the glance says it: the stamp as written, `T` and `Z` dropped to the minute. */
export function sinceText(stamp: string): string {
  const parts = /^(\d{4}-\d{2}-\d{2})T(\d{2}:\d{2})/.exec(stamp)

  return parts === null ? stamp : `${parts[1]} ${parts[2]} UTC`
}

/** The link as the glance shows it: the token elided. */
export function shownLink(server: ApogeeWebServer): string {
  return `http://127.0.0.1:${server.port}/open?token=…`
}

/** The glance over the binary, the pane's documents (for the widget's line) and the browser UI's state. */
export function glanceFace(binary: FoundBinary, channel: string, pane: PaneShown, { web, at }: WebShown): GlanceFace {
  const base = { line: glanceText(pane), tried: [] as ApogeePythonTried[], facts: [] as GlanceFace['facts'], setting: WEB_WORDS.setting }
  const said = web.said === undefined ? {} : { said: web.said }
  if (web.isStarting === true) return { ...base, status: WEB_WORDS.starting, buttons: [] }
  const server = web.server
  if (server?.kind === 'running') {
    const running = server.server
    if (!drives(running, binary, channel)) {
      return {
        ...base,
        status: `Apogee's page is running for ${running.binary.path} (${running.binary.channel} channel), not this session's ${binary.path}: Stop it, then Start.`,
        buttons: [{ key: 'stop', label: 'Stop' }],
        ...said,
      }
    }

    return {
      ...base,
      status: `Apogee's page is running, since ${sinceText(running.startedAt)}.`,
      facts: [
        { label: 'Tabs', value: String(running.tabs) },
        { label: 'Jobs', value: String(running.jobs) },
        { label: 'Drives', value: `${running.binary.path} · ${running.binary.version} · ${running.binary.channel} channel` },
        ...(running.python === undefined ? [] : [{ label: 'Runs on', value: `${running.python.path} ${running.python.version}` }]),
        { label: 'Heard from', value: heardFrom(running.heartbeatAt, at) },
      ],
      link: { text: shownLink(running), href: running.url },
      buttons: [
        ...(canOpen(web.platform) ? [{ key: 'open' as const, label: 'Open', isPrimary: true as const }] : []),
        { key: 'copy', label: 'Copy link' },
        { key: 'stop', label: 'Stop' },
      ],
      said: web.said ?? `It stops by itself after ${count(Math.round(running.idleStopSeconds / 60), 'minute')} with no tab open.`,
    }
  }
  const start: GlanceButton[] = [{ key: 'start', label: 'Start', isPrimary: true }]
  if (web.python?.kind === 'none') {
    return { ...base, status: `${WEB_WORDS.noPython} ${WEB_WORDS.installPython}`, tried: web.python.tried, buttons: start, ...said }
  }
  if (server?.kind === 'stale') {
    return { ...base, status: `Apogee's page is not running: its server was last heard from ${heardFrom(server.server.heartbeatAt, at)}. Start runs it again.`, buttons: start, ...said }
  }
  if (server?.kind === 'unreadable') {
    return { ...base, status: `Apogee's page's state could not be read: ${server.reason}`, buttons: start, ...said }
  }
  if (server === undefined) return { ...base, status: WEB_WORDS.reading, buttons: [], ...said }

  return { ...base, status: WEB_WORDS.stopped, buttons: start, ...said }
}

/** Whether the pane draws the glance: the option asks for it and the platform has the page. */
export function isGlanceShown(mode: 'glance' | 'detailed', web: WebShown): boolean {
  return mode === 'glance' && hasBrowserUi(web.web.platform)
}

/** `/apogee web`'s answer, and what the glance keeps after a Start. */
export function launchText(launch: Launch, binary: FoundBinary): string {
  if (launch.kind === 'unsupported') return WEB_WORDS.unsupported
  if (launch.kind === 'no-python') return noPythonText(launch.tried)
  if (launch.kind === 'no-data') return `Apogee's page could not start: the plugin has no data folder for its state (${launch.reason}).`
  if (launch.kind === 'other-binary') {
    return `Apogee's page is running for ${launch.server.binary.path} (${launch.server.binary.channel} channel), not this session's ${binary.path}: nothing was started. Run /apogee web stop first, then /apogee web.`
  }
  if (launch.kind === 'failed') return `Apogee's page could not start: ${launch.said}${launch.exitCode === undefined ? '' : ` (main.py exited with status ${launch.exitCode})`}`
  const server = launch.server
  const head = launch.isReused
    ? `Apogee's page was already running on 127.0.0.1:${server.port}, for ${server.binary.path} (${server.binary.channel} channel).`
    : `Apogee's page is running on 127.0.0.1:${server.port}, for ${server.binary.path} (${server.binary.channel} channel).`

  return `${head}\n${server.url}\n${openedText(launch.opened)}`
}

/** What the glance keeps of a launch: the launch's words, the link left out (the glance draws it, its token elided). */
export function launchSaid(launch: Launch, binary: FoundBinary): string {
  return launch.kind === 'running' ? openedText(launch.opened) : launchText(launch, binary)
}

/** What became of an Open. */
export function openedText(opened: OpenDone): string {
  if (opened.kind === 'opened') return WEB_WORDS.opened
  if (opened.kind === 'no-opener') return WEB_WORDS.noOpener
  if (opened.kind === 'not-running') return "Apogee's page is not running: Start runs it."

  return `It could not be opened in your browser (${opened.reason}): Copy link, then paste it into your browser.`
}

/** `/apogee web stop`'s answer, and what the glance keeps after a Stop. */
export function stopText(stop: Stop): string {
  if (stop.kind === 'unsupported') return WEB_WORDS.unsupported
  if (stop.kind === 'no-python') return noPythonText(stop.tried)
  if (stop.kind === 'no-data') return `Apogee's page could not be stopped: the plugin has no data folder for its state (${stop.reason}).`
  if (stop.kind === 'none-running') return 'No Apogee page was running.'
  if (stop.kind === 'failed') return `Apogee's page could not be stopped: ${stop.said}${stop.exitCode === undefined ? '' : ` (main.py exited with status ${stop.exitCode})`}`

  return stop.tabs === undefined || stop.tabs === 0 ? "Apogee's page stopped." : `Apogee's page stopped; ${count(stop.tabs, 'open tab')} lost it.`
}

/** No Python: each place tried with what it answered, and what to do. */
export function noPythonText(tried: readonly ApogeePythonTried[]): string {
  return [WEB_WORDS.noPython, ...tried.map(place => `  ${place.path}: ${place.answered}`), WEB_WORDS.installPython].join('\n')
}

function heardFrom(heartbeatAt: string, at: number): string {
  const beat = Date.parse(heartbeatAt)

  return Number.isNaN(beat) ? '—' : `${ageText(Math.max(0, at - beat))} ago`
}
