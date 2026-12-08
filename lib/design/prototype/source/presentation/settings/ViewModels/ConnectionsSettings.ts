import { HarnessRun, namesThisMachine, PairingAnswer, PairingCode, Pin, ServerError, ServerVersion } from '../../../business/reads/Connections'
import type { Channel, PairingOffer } from '../../../business/reads/Connections'
import { thisMac } from '../../shell/ViewModels/ConnectionIndicator'
import type { ConnectionState } from '../../shell/ViewModels/ConnectionIndicator'
import { Observable } from '../../styles/Observation/Observable'
import type { ConfirmWords } from './XcodeSettings'

/** A paired server, as the app keeps it (the Mac's `PairedServer`): no secret in it. */
export interface PairedServer {
  readonly id: string
  /** The certificate's name: `studio.local`. */
  readonly name: string
  readonly address: string
  readonly port: number
  readonly channel: string
  /** `POST /v1/pair`'s `paired_at`. */
  readonly pairedAt: string
}

/** What a server said when asked over TLS, before anything is exchanged: its certificate's name and the pin it pins to, or why nothing answered. */
export type ServerHello = { readonly case: 'answered'; readonly name: string; readonly pin: string } | { readonly case: 'unreachable'; readonly reason: string }

/** An HTTP answer: its status and its body, as the server sent them. */
export interface ServerAnswer {
  readonly status: number
  readonly body: string
}

/**
 * The connection to a server, as Settings › Connections uses it (the Mac's
 * `ServerConnection`, behind its `ConnectionTransport`): the TLS hello, 59a's
 * `POST /v1/pair`, and 59d's `POST /v1/harness/run`. A test or a preset hands
 * in a stand-in; nothing here opens a socket.
 */
export interface ServerAnswering {
  hello(address: string, port: number): Promise<ServerHello>
  /** `POST /v1/pair` with the proof made from `secret` (a typed code's normal form, or the QR code's secret) bound to `pin`. */
  pair(address: string, port: number, pin: string, secret: string, offer: { readonly name: string; readonly kind: string }): Promise<ServerAnswer | { readonly case: 'unreachable'; readonly reason: string }>
  /** `POST /v1/harness/run` of `argv` on a paired server, with its token. */
  run(server: PairedServer, argv: readonly string[]): Promise<ServerAnswer | { readonly case: 'unreachable'; readonly reason: string }>
}

/** The Keychain, for this device only (the Mac's `InfrastructureKeychain`): the token and the pin by server, never shown, logged or kept anywhere else. */
export interface DeviceKeychain {
  store(server: string, token: string, pin: string): void
  remove(server: string): void
}

/** A server that never answers: the door while the app has none. */
export const noServer: ServerAnswering = {
  hello: async () => ({ case: 'unreachable', reason: 'no server answers here' }),
  pair: async () => ({ case: 'unreachable', reason: 'no server answers here' }),
  run: async () => ({ case: 'unreachable', reason: 'no server answers here' }),
}

/** A Keychain that keeps the tokens in memory: a preview's and a test's. */
export class MemoryKeychain implements DeviceKeychain {
  readonly held = new Map<string, { readonly token: string; readonly pin: string }>()
  store(server: string, token: string, pin: string): void {
    this.held.set(server, { token, pin })
  }
  remove(server: string): void {
    this.held.delete(server)
  }
}

/** Who this app is: its channel, the name it offers a server, and this Mac's own names (an address naming one is refused). */
export interface ThisApp {
  readonly channel: Channel
  readonly deviceName: string
  readonly ownNames: readonly string[]
}

/** The pair sheet's two ways. */
export type PairWay = 'code' | 'qr'

/** One row of the Connections list. */
export interface ConnectionRowFace {
  /** `this-mac` for This Mac. */
  readonly id: string
  readonly name: string
  readonly detail: string
  readonly inUse: boolean
  readonly isServer: boolean
  /** The line under the row after Test: what it reached, or why not. */
  readonly test: { readonly shown: boolean; readonly ok: boolean; readonly text: string }
}

/** Everything the pair sheet draws. */
export interface PairSheetFace {
  readonly shown: boolean
  readonly title: string
  readonly step: 'enter' | 'compare'
  readonly way: PairWay
  readonly code: string
  readonly address: string
  readonly port: string
  readonly help: string
  /** After a QR code is read: `Read the code: 192.168.1.20:8080`. */
  readonly read: string
  readonly server: string
  readonly pin: string
  readonly compare: string
  /** Why it would not pair, in the sheet, in the danger color; the sheet stays open. */
  readonly refusal: string
  readonly canConnect: boolean
  readonly canPair: boolean
  readonly working: boolean
}

export interface ConnectionsFace {
  readonly lead: string
  readonly rows: readonly ConnectionRowFace[]
  /** Under the list while nothing is paired. */
  readonly empty: string
  readonly sheet: PairSheetFace
}

interface PairDraft {
  way: PairWay
  code: string
  address: string
  port: string
  offer: PairingOffer | undefined
  step: 'enter' | 'compare'
  hello: { readonly name: string; readonly pin: string } | undefined
  refusal: string | undefined
  working: boolean
}

const months = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec']

/** `2026-12-07T18:42:10Z` as the list says it: `Dec 7, 2026` (the date in UTC, as the server wrote it). */
export function pairedOn(stamp: string): string {
  const date = /^(\d{4})-(\d{2})-(\d{2})/.exec(stamp)
  if (!date) return stamp
  return `${months[Number(date[2]) - 1] ?? date[2]} ${Number(date[3])}, ${date[1]}`
}

const freshDraft = (): PairDraft => ({ way: 'code', code: '', address: '', port: '8080', offer: undefined, step: 'enter', hello: undefined, refusal: undefined, working: false })

/**
 * Settings › Connections (the Apple apps' APP-7a, drawn here first): where
 * the app runs Apogee -- This Mac over its pipes, or the person's own paired
 * `apogee serve` -- the pair sheet with its code or its QR code, the server's
 * name and the pin's first groups shown before anything is exchanged, each
 * refusal in the sheet, Test, New Window, Forget… asked first, and the one
 * value the window is handed (`state()`). The token goes to the Keychain the
 * moment `POST /v1/pair` says it, and nothing here keeps it. Plain
 * TypeScript: no React.
 */
export class ConnectionsSettings extends Observable {
  servers: readonly PairedServer[] = []
  /** The server in use, app-wide; `undefined` for This Mac. */
  active: string | undefined = undefined
  /** Whether the server in use answers. */
  reachable = true
  private tests = new Map<string, { readonly ok: boolean; readonly text: string }>()
  private draft: PairDraft | undefined = undefined
  private forgetting: string | undefined = undefined
  private nextId = 1

  say: ((text: string) => void) | undefined = undefined
  /** The shell's sheet host: the pair sheet. */
  present: (() => void) | undefined = undefined
  dismissSheet: (() => void) | undefined = undefined
  /** The shell's confirm host: Forget…. */
  ask: (() => void) | undefined = undefined
  /** Reads an image of a QR code, chosen or dropped: the payload it holds, or nothing. */
  readImage: () => Promise<string | undefined> = async () => undefined

  constructor(
    private readonly answering: ServerAnswering,
    private readonly keychain: DeviceKeychain,
    readonly app: ThisApp,
  ) {
    super()
  }

  /** The app's own name: `Apogee`, or `Apogee Dev` on the dev channel. */
  get appName(): string {
    return this.app.channel === 'dev' ? 'Apogee Dev' : 'Apogee'
  }

  /** The servers a preset starts with, as if paired, the one in use, and whether it answers. */
  start(servers: readonly PairedServer[], active?: string, reachable = true): void {
    this.servers = servers
    this.active = active
    this.reachable = reachable
    this.nextId = servers.length + 1
    this.changed()
  }

  /** The one value the window is handed. */
  state(): ConnectionState {
    return { servers: this.servers.map((server) => ({ id: server.id, name: server.name })), active: this.active, reachable: this.reachable, appName: this.appName }
  }

  server(id: string | undefined): PairedServer | undefined {
    return id === undefined ? undefined : this.servers.find((server) => server.id === id)
  }

  // MARK: - The list

  /** Use: This Mac (`thisMac`, or `undefined`) or a server, app-wide. */
  use(id: string | undefined): void {
    const server = id === thisMac ? undefined : id
    if (server !== undefined && this.server(server) === undefined) return
    this.active = server
    this.reachable = true
    this.changed()
  }

  /** The server in use was lost: the app says so, and never falls back to this Mac. */
  lost(): void {
    this.reachable = false
    this.changed()
  }

  /** Test: `apogee version` on the server, over 59d's run, said under its row. */
  async test(id: string): Promise<void> {
    const server = this.server(id)
    if (!server) return
    const answer = await this.answering.run(server, ['version'])
    const version = 'status' in answer ? HarnessRun.of(answer.body) : undefined
    const read = version ? ServerVersion.of(version.stdout) : undefined
    if (read) this.tests.set(id, { ok: true, text: `Reached ${server.name}: apogee ${read.version}, ${read.channel} channel` })
    else {
      const reason = 'reason' in answer ? answer.reason : (ServerError.message(answer.body) ?? `it answered ${answer.status}`)
      this.tests.set(id, { ok: false, text: `Could not reach ${server.name}: ${reason}` })
    }
    this.changed()
  }

  /** Try again, on the banner: the server in use asked again; it answers, or the toast says why not. */
  async tryAgain(): Promise<void> {
    const server = this.server(this.active)
    if (!server) return
    const hello = await this.answering.hello(server.address, server.port)
    if (hello.case === 'answered') {
      this.reachable = true
      this.changed()
    } else this.say?.(`Could not reach ${server.name}: ${hello.reason}`)
  }

  /** New Window on a server: a second window over it, this one keeping its own. The design draws one window, so the toast says what opens. */
  newWindow(id: string): void {
    const server = this.server(id)
    if (!server) return
    const here = this.server(this.active)?.name ?? 'This Mac'
    this.say?.(`A new window opens on ${server.name}. This one stays on ${here}.`)
  }

  /** Forget…: asked first. */
  askToForget(id: string): void {
    if (!this.server(id)) return
    this.forgetting = id
    this.ask?.()
  }

  get confirmWords(): ConfirmWords | undefined {
    const server = this.server(this.forgetting)
    if (!server) return undefined
    return {
      title: `Forget ${server.name}?`,
      body: `This Mac's token for ${server.name} is deleted from the Keychain. The server still lists this Mac until you run apogee devices revoke on it. To use it again, pair again.`,
      confirm: 'Forget',
    }
  }

  /** Forget, once the person said yes: the token and pin out of the Keychain, the row gone, This Mac in use if it was. */
  forget(): void {
    const id = this.forgetting
    this.forgetting = undefined
    if (id === undefined) return
    this.keychain.remove(id)
    this.servers = this.servers.filter((server) => server.id !== id)
    this.tests.delete(id)
    if (this.active === id) {
      this.active = undefined
      this.reachable = true
    }
    this.changed()
  }

  dismissForget(): void {
    this.forgetting = undefined
    this.changed()
  }

  // MARK: - The pair sheet

  /** Pair…: the sheet, on its code. */
  openPair(): void {
    this.draft = freshDraft()
    this.changed()
    this.present?.()
  }

  cancelPair(): void {
    this.draft = undefined
    this.changed()
    this.dismissSheet?.()
  }

  setWay(way: PairWay): void {
    this.edit((draft) => (draft.way = way))
  }

  typeCode(text: string): void {
    this.edit((draft) => (draft.code = text))
  }

  typeAddress(text: string): void {
    this.edit((draft) => (draft.address = text))
  }

  typePort(text: string): void {
    this.edit((draft) => (draft.port = text))
  }

  /** Choose an image…, or one dropped: the QR code's payload read, its first address and port taken. */
  async chooseImage(): Promise<void> {
    const text = await this.readImage()
    const offer = text === undefined ? undefined : PairingCode.offer(text)
    this.edit((draft) => {
      draft.offer = offer
      draft.refusal = offer ? undefined : 'That image holds no Apogee pairing code. On the server, run apogee devices pair and use the QR code it prints.'
      if (offer) {
        draft.address = offer.addresses[0] ?? ''
        draft.port = String(offer.port)
      }
    })
  }

  private get port(): number | undefined {
    const port = Number(this.draft?.port ?? '')
    return Number.isInteger(port) && port > 0 && port < 65536 ? port : undefined
  }

  get canConnect(): boolean {
    const draft = this.draft
    if (!draft || draft.working || draft.step !== 'enter') return false
    if (draft.way === 'qr') return draft.offer !== undefined
    return PairingCode.complete(draft.code) && draft.address.trim() !== '' && this.port !== undefined
  }

  /** Connect: this Mac refused first; then the server asked over TLS, nothing exchanged, its name and pin shown to compare. */
  async connect(): Promise<void> {
    const draft = this.draft
    const port = this.port
    if (!draft || !this.canConnect || port === undefined) return
    const address = draft.address.trim()
    if (namesThisMachine(address, this.app.ownNames)) {
      this.edit((d) => (d.refusal = 'That address is this Mac. A Mac with Apogee keeps its pipes: pair with your server on another machine.'))
      return
    }
    this.edit((d) => {
      d.working = true
      d.refusal = undefined
    })
    const hello = await this.answering.hello(address, port)
    this.edit((d) => {
      d.working = false
      if (hello.case === 'unreachable') d.refusal = `Could not reach ${address}:${port}: ${hello.reason}.`
      else {
        d.step = 'compare'
        d.hello = { name: hello.name, pin: hello.pin }
      }
    })
  }

  /** Pair: the code (or the QR code's secret) proven against the pin the person compared, the token to the Keychain, the server's channel checked. */
  async pair(): Promise<void> {
    const draft = this.draft
    const port = this.port
    const hello = draft?.hello
    if (!draft || !hello || draft.working || port === undefined) return
    const address = draft.address.trim()
    const secret = draft.way === 'qr' && draft.offer ? draft.offer.secret : PairingCode.normal(draft.code)
    this.edit((d) => {
      d.working = true
      d.refusal = undefined
    })
    const answer = await this.answering.pair(address, port, hello.pin, secret, { name: this.app.deviceName, kind: 'mac' })
    if (!('status' in answer)) return this.refuse(`Could not reach ${address}:${port}: ${answer.reason}.`)
    if (answer.status === 401) return this.refuse('The server refused the code: it may have expired, been used, or been mistyped. Run apogee devices pair again on the server.')
    const paired = answer.status === 200 ? PairingAnswer.of(answer.body) : undefined
    if (!paired) return this.refuse(ServerError.message(answer.body) ?? `The server answered ${answer.status}.`)
    const id = `server-${this.nextId}`
    this.nextId += 1
    this.keychain.store(id, paired.token, paired.pin)
    const server: PairedServer = { id, name: hello.name, address, port, channel: '', pairedAt: paired.pairedAt }
    const ran = await this.answering.run(server, ['version'])
    const version = 'status' in ran ? HarnessRun.of(ran.body) : undefined
    const read = version ? ServerVersion.of(version.stdout) : undefined
    if (!read) {
      this.keychain.remove(id)
      return this.refuse(`Could not reach ${address}:${port}: ${'reason' in ran ? ran.reason : (ServerError.message(ran.body) ?? `it answered ${ran.status}`)}.`)
    }
    if (read.channel !== this.app.channel) {
      this.keychain.remove(id)
      return this.refuse(this.wrongChannel(hello.name, read.channel, paired.name))
    }
    this.servers = [...this.servers, { ...server, channel: read.channel }]
    this.draft = undefined
    this.changed()
    this.dismissSheet?.()
    this.say?.(`Paired with ${hello.name}`)
  }

  /** A dev build pairs only with a dev server, the release app only with a release one. */
  private wrongChannel(name: string, channel: string, device: string): string {
    const revoke = `On the server, run apogee devices revoke ${device} to remove this Mac.`
    return this.app.channel === 'dev'
      ? `${name} is on the ${channel} channel. Apogee Dev pairs only with a dev server (apogee-dev serve). ${revoke}`
      : `${name} is on the ${channel} channel. Apogee pairs only with a release server (apogee serve). ${revoke}`
  }

  private refuse(text: string): void {
    this.edit((d) => {
      d.working = false
      d.refusal = text
    })
  }

  private edit(change: (draft: PairDraft) => void): void {
    if (!this.draft) return
    change(this.draft)
    this.changed()
  }

  // MARK: - The face

  face(): ConnectionsFace {
    const line = (id: string) => {
      const test = this.tests.get(id)
      return test ? { shown: true, ok: test.ok, text: test.text } : { shown: false, ok: false, text: '' }
    }
    const draft = this.draft ?? freshDraft()
    const hello = draft.hello
    return {
      lead: 'Where this app runs Apogee: the apogee on this Mac, over its pipes, or your own apogee serve on another machine, paired once.',
      rows: [
        { id: thisMac, name: 'This Mac', detail: 'The apogee on this Mac, over its pipes', inUse: this.active === undefined, isServer: false, test: { shown: false, ok: false, text: '' } },
        ...this.servers.map((server): ConnectionRowFace => ({
          id: server.id,
          name: server.name,
          detail: `${server.address}:${server.port} · ${server.channel} channel · paired ${pairedOn(server.pairedAt)}`,
          inUse: this.active === server.id,
          isServer: true,
          test: line(server.id),
        })),
      ],
      empty: this.servers.length === 0 ? 'No server paired. On the machine that serves, run apogee devices pair, then choose Pair… here.' : '',
      sheet: {
        shown: this.draft !== undefined,
        title: 'Pair with a server',
        step: draft.step,
        way: draft.way,
        code: draft.code,
        address: draft.address,
        port: draft.port,
        help: 'On the server, run apogee devices pair. It prints the code, its addresses, the port and the pin.',
        read: draft.offer ? `Read the code: ${draft.offer.addresses[0] ?? ''}:${draft.offer.port}` : '',
        server: hello ? `Server: ${hello.name}` : '',
        pin: hello ? `Pin: ${Pin.firstGroups(hello.pin)}` : '',
        compare: hello ? "Compare the pin with the server's start line (apogee serve: TLS pin sha256//…). Pair only if they match." : '',
        refusal: draft.refusal ?? '',
        canConnect: this.canConnect,
        canPair: draft.step === 'compare' && !draft.working && draft.refusal === undefined,
        working: draft.working,
      },
    }
  }
}
