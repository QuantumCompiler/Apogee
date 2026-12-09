import { Observable } from '../../styles/Observation/Observable'
import type { Destination } from './Destination'

/** This Mac's id where a list or a menu names it beside the servers. */
export const thisMac = 'this-mac'

/** One paired server, as the indicator and its menu name it. */
export interface ServerChoice {
  readonly id: string
  readonly name: string
}

/**
 * The one value the window is handed of the app's connection (the Apple
 * apps' APP-7a): the paired servers, which one is in use (`undefined` for
 * This Mac), whether it answers, and the app's own name (`Apogee`, or
 * `Apogee Dev` on the dev channel). Settings › Connections owns it; the
 * shell only draws it.
 */
export interface ConnectionState {
  readonly servers: readonly ServerChoice[]
  readonly active: string | undefined
  readonly reachable: boolean
  readonly appName: string
}

/** One line of the indicator's menu. */
export type ConnectionMenuItem =
  | { readonly case: 'choice'; readonly label: string; readonly checked: boolean; readonly server: string }
  | { readonly case: 'divider' }
  | { readonly case: 'newWindow'; readonly label: string; readonly server: string }
  | { readonly case: 'connections'; readonly label: string }

/** Everything the window draws of the connection, as words. */
export interface ConnectionFace {
  /** Whether anything is drawn: only once a server is paired, so with none the window is exactly today's. */
  readonly shown: boolean
  /** The window's title: `Apogee`, or `Apogee — studio.local` on a server. */
  readonly title: string
  readonly indicator: { readonly icon: 'laptop' | 'server' | 'warning'; readonly label: string; readonly warning: boolean }
  readonly menu: readonly ConnectionMenuItem[]
  /** The banner over the place while the server in use is lost: never a fallback to this Mac. */
  readonly banner: { readonly shown: boolean; readonly title: string; readonly text: string }
}

/** What a place whose work is this Mac's own draws in place of its content while a server is in use (7c retires it). */
export interface LocalOnlyFace {
  readonly title: string
  readonly text: string
  readonly button: string
}

/** The places whose work is this Mac's own files, and the name each says: Video (with Compose, its second tab) and Voice. */
const localOnlyPlaces: Readonly<Partial<Record<Destination, string>>> = { video: 'Video', voice: 'Voice' }

/**
 * The window's connection indicator (the Apple apps' APP-7a, drawn here
 * first): the toolbar item at the trailing edge, its menu, the window's
 * title, the unreachable banner and the place-not-yet-remote state, all from
 * the one `ConnectionState` it is handed. Its doors are closures the
 * composition wires to Settings › Connections. Plain TypeScript: no React,
 * no place.
 */
export class ConnectionIndicator extends Observable {
  state: ConnectionState = { servers: [], active: undefined, reachable: true, appName: 'Apogee' }

  /** Use This Mac (`thisMac`) or a server, app-wide. */
  choose: ((server: string) => void) | undefined = undefined
  /** New Window on a server: a second window over it, this one keeping its own. */
  newWindow: ((server: string) => void) | undefined = undefined
  /** Connections…: Settings › Connections. */
  openConnections: (() => void) | undefined = undefined
  /** Try again: the lost server asked again, its session reattached. */
  tryAgain: (() => void) | undefined = undefined

  show(state: ConnectionState): void {
    this.state = state
    this.changed()
  }

  /** The server in use, where one is. */
  get server(): ServerChoice | undefined {
    const active = this.state.active
    return active === undefined ? undefined : this.state.servers.find((server) => server.id === active)
  }

  /** The session header's small line: `on studio.local` on a server, nothing on This Mac. */
  get runsOn(): string {
    const server = this.server
    return server ? `on ${server.name}` : ''
  }

  face(): ConnectionFace {
    const { servers, reachable, appName } = this.state
    const server = this.server
    const lost = server !== undefined && !reachable
    return {
      shown: servers.length > 0,
      title: server ? `${appName} — ${server.name}` : appName,
      indicator: server ? { icon: lost ? 'warning' : 'server', label: lost ? `${server.name} — unreachable` : server.name, warning: lost } : { icon: 'laptop', label: 'This Mac', warning: false },
      menu: [
        { case: 'choice', label: 'This Mac', checked: server === undefined, server: thisMac },
        ...servers.map((choice): ConnectionMenuItem => ({ case: 'choice', label: choice.name, checked: choice.id === server?.id, server: choice.id })),
        { case: 'divider' },
        ...servers.map((choice): ConnectionMenuItem => ({ case: 'newWindow', label: `New Window on ${choice.name}`, server: choice.id })),
        { case: 'connections', label: 'Connections…' },
      ],
      banner: lost ? { shown: true, title: `${server.name} is unreachable`, text: 'The app never falls back to this Mac. A session in flight runs on at the server; Try again reattaches it.' } : { shown: false, title: '', text: '' },
    }
  }

  /** What `destination` draws in place of its content while a server is in use, where its work is this Mac's own; `undefined` everywhere else. */
  localOnly(destination: Destination): LocalOnlyFace | undefined {
    const place = localOnlyPlaces[destination]
    const server = this.server
    if (place === undefined || server === undefined) return undefined
    return {
      title: 'On this Mac only for now',
      text: `${place} works with files on this Mac. While ${server.name} is in use, use it from This Mac (the indicator, or Settings › Connections).`,
      button: 'Use This Mac',
    }
  }
}
