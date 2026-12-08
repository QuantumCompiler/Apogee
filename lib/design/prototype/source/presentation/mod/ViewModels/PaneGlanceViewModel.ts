import { JSONValue } from '../../../data/protocol/JSONValue'
import { Observable } from '../../styles/Observation/Observable'
import { ageText, stamp } from './WebPageViewModel'
import type { WebPageViewModel } from './WebPageViewModel'

/**
 * The mod's server as the glance reads it, from its state file (`web.json`,
 * shape `web-1`, mod 3a): where it listens, the binary it drives, the
 * Python it runs on, since when, its tabs and jobs. The token is never
 * read here: the link is drawn with it elided.
 */
export interface WebServerState {
  readonly port: number
  readonly binary: string
  readonly channel: string
  readonly version: string
  readonly python: string
  readonly startedAt: string
  readonly heartbeatAt: string
  readonly tabs: number
  readonly jobs: number
  readonly idleStopSeconds: number
}

export const WebServerState = {
  /** The state file's text, read; undefined when it is not `web-1`. */
  of(text: string): WebServerState | undefined {
    const value = JSONValue.object(JSONValue.parse(text))
    if (!value || JSONValue.string(value.shape) !== 'web-1') return undefined
    const binary = JSONValue.object(value.binary)
    const python = JSONValue.object(value.python)
    return {
      port: JSONValue.int(value.port) ?? 0,
      binary: JSONValue.string(binary?.path) ?? '',
      channel: JSONValue.string(binary?.channel) ?? '',
      version: JSONValue.string(binary?.version) ?? '',
      python: `${JSONValue.string(python?.path) ?? ''} ${JSONValue.string(python?.version) ?? ''}`.trim(),
      startedAt: JSONValue.string(value.started_at) ?? '',
      heartbeatAt: JSONValue.string(value.heartbeat_at) ?? '',
      tabs: JSONValue.int(value.tabs) ?? 0,
      jobs: JSONValue.int(value.jobs) ?? 0,
      idleStopSeconds: JSONValue.int(value.idle_stop_seconds) ?? 1800,
    }
  },
}

/** Where the mod looks for Python, in order (mod 3d's ladder), and what each answered on the could-not-start board. */
export const pythonLadder: ReadonlyArray<{ readonly path: string; readonly answered: string }> = [
  { path: 'the python option', answered: 'not set' },
  { path: '/opt/homebrew/bin/python3', answered: 'not found' },
  { path: '/usr/bin/python3', answered: '3.8.9, older than 3.9' },
]

/** The glance's state: the server running, starting, could not start, or stopped. */
export type GlanceState = 'running' | 'starting' | 'could-not-start' | 'stopped'

export interface PaneGlanceFace {
  readonly title: string
  /** The widget's line: "Apogee: N runs training · backend vN". */
  readonly line: string
  readonly state: GlanceState
  readonly status: string
  readonly facts: ReadonlyArray<{ readonly label: string; readonly value: string }>
  /** The link as the glance shows it, its token elided. */
  readonly link: string | undefined
  readonly acts: ReadonlyArray<{ readonly label: string; readonly primary?: true; readonly run: () => void }>
  readonly tried: ReadonlyArray<{ readonly path: string; readonly answered: string }>
  readonly said: string | undefined
  /** Whether the old detailed pane is drawn in place of the glance (the `pane` option set to `detailed`). */
  readonly classic: boolean
  readonly setting: string
}

/** The words the glance says (mod 3d). */
export const glanceWords = {
  title: 'Apogee',
  running: (since: string) => `Apogee’s page is running, since ${since}.`,
  starting: 'Starting Apogee’s page…',
  couldNotStart: 'Apogee’s page could not start: no Python 3.9 or later was found. Install Python 3.9 or later, or set the python option to one. The rest of the mod works without it.',
  stopped: 'Apogee’s page is not running. Start runs it on 127.0.0.1 for this binary.',
  opened: 'Opened in your browser.',
  copied: 'Copied the link. It opens the page once; the address bar then drops it.',
  setting: 'The detailed pane, as it was, is kept behind the pane option (detailed) for v0.2.4.',
  stops: (minutes: number) => `It stops by itself after ${minutes} minutes with no tab open.`,
} as const

/**
 * The pane's glance (design 2a; mod 3d builds it): whether the mod's page
 * runs, since when, its tabs and jobs, and the binary and channel it
 * drives, with Open, Copy link and Stop (Start when none runs); the widget
 * placement's one line, "Apogee: N runs training · backend vN"; and, behind
 * the `pane` option, the old detailed pane, which reads the same documents
 * as the page. Plain TypeScript: the view draws `face()`.
 */
export class PaneGlanceViewModel extends Observable {
  state: GlanceState
  classic: boolean
  said: string | undefined = undefined

  constructor(
    readonly page: WebPageViewModel,
    private readonly server: WebServerState | undefined,
    private readonly clock: { readonly now: Date },
    start: 'running' | 'could-not-start' | 'classic' = 'running',
  ) {
    super()
    this.state = start === 'could-not-start' ? 'could-not-start' : server === undefined ? 'stopped' : 'running'
    this.classic = start === 'classic'
    page.subscribe(() => this.changed())
  }

  open(): void {
    this.said = glanceWords.opened
    this.changed()
  }

  copyLink(): void {
    this.said = glanceWords.copied
    this.changed()
  }

  stop(): void {
    this.state = 'stopped'
    this.said = undefined
    this.changed()
  }

  start(): void {
    this.state = 'starting'
    this.said = undefined
    this.changed()
  }

  /** The widget's line, as the mod's `glanceText` says it, over the page's own reads. */
  line(): string {
    const training = this.page.face().training
    const ledger = this.page.face().ledger
    const running = training.summary === '' ? 'training unread' : training.summary.split(' · ')[2] ?? ''
    const versions = ledger.ledgers.length === 0 ? (ledger.empty === undefined ? 'ledger unread' : 'no version promoted') : ledger.ledgers.map((one) => `${one.backend} ${one.versions.find((version) => version.active) ? `v${one.versions.find((version) => version.active)?.version}` : '(no active version said)'}`).join(', ')
    return `Apogee: ${running === 'nothing training' ? 'nothing running' : running} · ${versions}`
  }

  face(): PaneGlanceFace {
    const server = this.server
    const running = this.state === 'running' && server !== undefined
    const since = server === undefined ? '' : stamp(server.startedAt)
    const status = this.state === 'running' ? glanceWords.running(since) : this.state === 'starting' ? glanceWords.starting : this.state === 'could-not-start' ? glanceWords.couldNotStart : glanceWords.stopped
    const heartbeat = server === undefined ? undefined : this.clock.now.getTime() - Date.parse(server.heartbeatAt)
    return {
      title: glanceWords.title,
      line: this.line(),
      state: this.state,
      status,
      facts:
        running && server
          ? [
              { label: 'Tabs', value: String(server.tabs) },
              { label: 'Jobs', value: String(server.jobs) },
              { label: 'Drives', value: `${server.binary} · apogee ${server.version} · ${server.channel} channel` },
              { label: 'Runs on', value: server.python },
              { label: 'Heard from', value: heartbeat === undefined || Number.isNaN(heartbeat) ? '—' : `${ageText(Math.max(0, heartbeat))} ago` },
            ]
          : [],
      link: running && server ? `http://127.0.0.1:${server.port}/open?token=…` : undefined,
      acts: running
        ? [
            { label: 'Open', primary: true, run: () => this.open() },
            { label: 'Copy link', run: () => this.copyLink() },
            { label: 'Stop', run: () => this.stop() },
          ]
        : this.state === 'starting'
          ? []
          : [{ label: 'Start', primary: true, run: () => this.start() }],
      tried: this.state === 'could-not-start' ? pythonLadder : [],
      said: this.said ?? (running && server ? glanceWords.stops(Math.round(server.idleStopSeconds / 60)) : undefined),
      classic: this.classic,
      setting: glanceWords.setting,
    }
  }
}
