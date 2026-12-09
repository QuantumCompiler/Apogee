import { CommandOutcome } from '../../../business/reads/CommandRunning'
import type { CommandRunning } from '../../../business/reads/CommandRunning'
import { ReadOutcome } from '../../../business/reads/ReadRunner'
import { Activity, AppsList, AuditLog, DevicesList, PairingOffer, People, ServeConfig, ServeService, ServeStatus, Usage, olderApogee, scopeParts, servesHere } from '../../../business/reads/Server'
import type { ActivityRow, AppScope, AuditEntry, PairedApp, Person, PersonUsage, ServedServer } from '../../../business/reads/Server'
import type { ReadDocument } from '../../../data/protocol/ReadDocument'
import { Observable } from '../../styles/Observation/Observable'
import { serverKeyOf, serverPlaces, serverPlaceTitles } from './ServerKeys'
import type { ServerPlace } from './ServerKeys'

/** What the window needs of the clock: now, and its ticks, to count a pairing's expiry down and look again for its redemption. */
export interface ServerClock {
  readonly now: Date
  onTick(listener: (tick: number) => void): () => void
}

/** One read's state: not yet read, its document, the CLI's refusal of a word an older apogee lacks, or another failure in its words. */
type Read<T> = { readonly case: 'unread' } | { readonly case: 'read'; readonly value: T } | { readonly case: 'older' } | { readonly case: 'failed'; readonly words: string }

const unread = { case: 'unread' } as const

/** The release each place's words arrived with, as its fallback line names it (ADR 0006: an older apogee draws the fallback, never an empty place). */
export const fallbacks: Readonly<Record<ServerPlace, string>> = {
  server: 'This apogee doesn’t report its server yet: serve status, the background service and the config’s serve section arrive with apogee 0.2.4. Until then, run apogee serve at a prompt, and every change applies when the server restarts.',
  devices: 'This apogee doesn’t pair devices yet: devices arrives with apogee 0.2.3.',
  apps: 'This apogee doesn’t pair apps yet: apps arrives with apogee 0.2.3.',
  activity: 'This apogee doesn’t report who is connected yet: serve activity arrives with apogee 0.2.4.',
  audit: 'Nothing is recorded yet: the audit log arrives with apogee 0.2.4.',
  people: 'This server has one person, its owner. Members arrive with apogee 0.2.4.',
}

/** The honesty line Activity and People carry (the user's call, 2026-11-14). */
export const honestyLine = 'Apogee doesn’t show anyone’s conversations here. Anyone who controls this Mac can still read its disk.'

/** A change the window asks before making, by kind. */
export type ServerConfirm = 'stop' | 'restart' | 'uninstall' | 'revokeDevice' | 'revokeApp' | 'removePerson' | 'markAdmin'

/** A sheet the window opens over itself. */
export type ServerSheet = 'pair' | 'scope' | 'member'

/** The Apogee menu, as the harness window draws it: its items, the server window's only on the Mac that serves. */
export interface MenuItem {
  readonly label: string
  readonly keys: string
  readonly server?: true
}

/** The harness window's Apogee menu (the way in): "Apogee Server…" on ⌥⌘S only when the local CLI says this Mac serves. */
export function apogeeMenu(serves: boolean): MenuItem[] {
  return [
    { label: 'About Apogee', keys: '' },
    { label: 'Settings…', keys: '⌘,' },
    ...(serves ? [{ label: 'Apogee Server…', keys: '⌥⌘S', server: true as const }] : []),
    { label: 'Hide Apogee', keys: '⌘H' },
    { label: 'Quit Apogee', keys: '⌘Q' },
  ]
}

/** A labelled fact: its name, its value, and a note under it. */
export interface Fact {
  readonly label: string
  readonly value: string
  readonly note?: string
  readonly tone?: 'accent' | 'warning' | 'error' | 'billed'
}

/** A button the face offers: its words, and the confirm or command it runs. */
export interface Act {
  readonly label: string
  readonly primary?: boolean
  readonly run: () => void
}

/** Words for a time the CLI printed (UTC), as the window says it: `11:58` today, else `Nov 9`. */
export function when(iso: string, now: Date): string {
  const time = new Date(iso)
  if (Number.isNaN(time.getTime())) return iso
  const sameDay = time.toISOString().slice(0, 10) === now.toISOString().slice(0, 10)
  if (sameDay) return time.toISOString().slice(11, 16)
  const month = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'][time.getUTCMonth()] ?? ''
  return `${month} ${time.getUTCDate()}`
}

/** A count of tokens as the window says it: `9,580 tokens`. */
const tokens = (count: number): string => `${count.toLocaleString('en-US')} tokens`
const plural = (count: number, one: string, many = `${one}s`): string => `${count} ${count === 1 ? one : many}`
/** An AppScope part's words, as `apps pair` prints them. */
export const scopePartWords: Readonly<Record<(typeof scopeParts)[number], string>> = {
  backends: 'Models',
  collections: 'Collections',
  tools: 'Tool classes',
  commands: 'Commands',
  tasks: 'Task kinds',
}
const listed = (items: readonly string[]): string => (items.length === 0 ? 'none' : items.join(', '))

/**
 * The Apogee Server window (the Apple apps' APP-10a, drawn here first; 10b
 * builds it as `PresentationServer`, 10c builds People): a second window,
 * offered only on the Mac that serves, administering that Mac's server by
 * driving the local `apogee` over pipes -- reads and commands, as every
 * place does, never the port. Its six places read the CLI's tracks 62 and 63
 * documents; every change is the verb a person types, asked first where it
 * drops someone, and read back after. Against an older apogee each place
 * says its fallback, naming the release that brings it. Plain TypeScript:
 * the view draws `face()`.
 */
export class ServerWindowViewModel extends Observable {
  readonly title = 'Apogee Server'
  place: ServerPlace = 'server'
  sheet: ServerSheet | undefined = undefined
  confirm: ServerConfirm | undefined = undefined
  /** The device, app or person a confirm or sheet is about. */
  subject = ''
  /** The audit list's filter, by who. */
  auditWho: 'everyone' | 'local' | 'device' | 'app' = 'everyone'
  /** The last line a change left: its read-back, or the CLI's refusal in its words. */
  said = ''

  private binary: string | undefined = undefined
  private status: Read<ServeStatus> = unread
  private service: Read<ServeService> = unread
  private config: Read<ServeConfig> = unread
  private devices: Read<DevicesList> = unread
  private apps: Read<readonly PairedApp[]> = unread
  private activity: Read<{ readonly since: string; readonly rows: readonly ActivityRow[] }> = unread
  private audit: Read<{ readonly keepDays: number; readonly entries: readonly AuditEntry[] }> = unread
  private people: Read<readonly Person[]> = unread
  private usage: Read<{ readonly people: readonly PersonUsage[] }> = unread
  private offer: Read<PairingOffer> = unread
  /** The name the pending pairing was redeemed as, once a read-back shows it. */
  private pairedAs: string | undefined = undefined
  private lastLook = 0

  constructor(
    private readonly runner: CommandRunning,
    private readonly clock: ServerClock,
  ) {
    super()
    // While the pairing sheet waits, look again every five ticks (2 s) for the pairing redeemed, as the Mac re-reads devices list.
    clock.onTick((tick) => {
      if (this.sheet !== 'pair' || this.pairedAs !== undefined || tick - this.lastLook < 5) return
      this.lastLook = tick
      void this.lookForPairing()
    })
  }

  connect(binary: string | undefined): void {
    this.binary = binary
  }

  /** The window opened: what the Server place and the way in read -- the status, the service and how clients connect. */
  async open(): Promise<void> {
    ;[this.status, this.service, this.config] = await Promise.all([this.read(['serve', 'status'], ServeStatus.of), this.read(['serve', 'service', 'status'], ServeService.of), this.read(['config', 'get', 'serve'], ServeConfig.of)])
    this.changed()
  }

  /** Whether this Mac serves, as the local CLI says it: what shows the menu's item. */
  get serves(): boolean {
    if (this.status.case !== 'read') return false
    return servesHere(this.status.value, this.service.case === 'read' ? this.service.value : undefined, this.config.case === 'read' ? this.config.value : undefined)
  }

  /** Goes to a place and reads what it shows. */
  async go(place: ServerPlace): Promise<void> {
    this.place = place
    this.changed()
    if (place === 'devices' || place === 'apps') await this.readDevicesAndApps()
    if (place === 'activity') [this.activity, this.usage] = await Promise.all([this.read(['serve', 'activity'], Activity.of), this.read(['usage'], Usage.of)])
    if (place === 'audit') this.audit = await this.read(['audit', 'list'], AuditLog.of)
    if (place === 'people') await this.readPeople()
    this.changed()
  }

  setAuditWho(who: ServerWindowViewModel['auditWho']): void {
    this.auditWho = who
    this.changed()
  }

  // MARK: - Sheets and confirms

  /** Pair…: `devices pair` over the pipes, the one place a code is minted and shown. */
  async openPair(): Promise<void> {
    this.sheet = 'pair'
    this.pairedAs = undefined
    this.lastLook = 0
    this.changed()
    this.offer = await this.read(['devices', 'pair'], (document) => {
      const offer = PairingOffer.of(document)
      if (!offer) throw new Error('not a pairing offer')
      return offer
    })
    this.changed()
  }

  /** An app's scope beside what it asked for. */
  async openScope(app: string): Promise<void> {
    if (this.apps.case === 'unread') await this.readDevicesAndApps()
    this.subject = app
    this.sheet = 'scope'
    this.changed()
  }

  /** A member's page. */
  async openMember(name: string): Promise<void> {
    if (this.people.case === 'unread') await this.readPeople()
    this.subject = name
    this.sheet = 'member'
    this.changed()
  }

  closeSheet(): void {
    this.sheet = undefined
    this.changed()
  }

  ask(kind: ServerConfirm, subject = ''): void {
    this.confirm = kind
    this.subject = subject
    this.changed()
  }

  dismissConfirm(): void {
    this.confirm = undefined
    this.changed()
  }

  /** A confirm answered: its verb, then the read that shows it. */
  async confirmed(): Promise<void> {
    const kind = this.confirm
    const subject = this.subject
    this.confirm = undefined
    this.changed()
    if (kind === undefined) return
    const verbs: Record<ServerConfirm, string[]> = {
      stop: ['serve', 'service', 'stop'],
      restart: ['serve', 'service', 'restart'],
      uninstall: ['serve', 'service', 'uninstall'],
      revokeDevice: ['devices', 'revoke', subject],
      revokeApp: ['apps', 'revoke', subject],
      removePerson: ['people', 'remove', subject, '--yes'],
      markAdmin: ['devices', 'admin', subject, 'on'],
    }
    await this.run(verbs[kind])
  }

  /** Install as a background service, Start, or Reload: asked of nobody, since they drop no one. */
  async install(): Promise<void> {
    await this.run(['serve', 'service', 'install'])
  }

  async start(): Promise<void> {
    await this.run(['serve', 'service', 'start'])
  }

  async reload(): Promise<void> {
    await this.run(['serve', 'reload'])
  }

  /** Grant what it asked for: `apps scope NAME --grant-requested`. */
  async grantRequested(app: string): Promise<void> {
    await this.run(['apps', 'scope', app, '--grant-requested'])
  }

  /** A change made through its verb, then everything read back. */
  private async run(args: readonly string[]): Promise<void> {
    if (this.binary === undefined) return
    const outcome = await this.runner.command(this.binary, args)
    this.said = CommandOutcome.failure(outcome) ?? `apogee ${args.join(' ')}: done.`
    await this.open()
    if (this.place !== 'server') await this.go(this.place)
    this.changed()
  }

  private async lookForPairing(): Promise<void> {
    const offer = this.offer.case === 'read' ? this.offer.value : undefined
    if (!offer) return
    this.devices = await this.read(['devices', 'list'], DevicesList.of)
    if (this.devices.case === 'read') {
      const row = this.devices.value.pending.find((pending) => pending.id === offer.pendingId)
      if (row?.state === 'paired' && row.pairedAs !== undefined) this.pairedAs = row.pairedAs
    }
    this.changed()
  }

  private async readDevicesAndApps(): Promise<void> {
    ;[this.devices, this.apps] = await Promise.all([this.read(['devices', 'list'], DevicesList.of), this.read(['apps', 'list'], (document) => AppsList.of(document).apps)])
  }

  private async readPeople(): Promise<void> {
    ;[this.people, this.usage] = await Promise.all([this.read(['people', 'list'], People.of), this.read(['usage'], Usage.of)])
  }

  private async read<T>(args: readonly string[], decode: (document: ReadDocument) => T): Promise<Read<T>> {
    if (this.binary === undefined) return { case: 'failed', words: 'apogee is not installed' }
    const read = await this.runner.readKeepingStderr(this.binary, args)
    const outcome = read.outcome
    if (outcome.case === 'document') {
      try {
        return { case: 'read', value: decode(outcome.document) }
      } catch {
        return { case: 'failed', words: 'apogee printed a document this window does not read' }
      }
    }
    if (outcome.case === 'failed' && outcome.exit.reason === 'exited' && olderApogee(outcome.exit.status, read.stderrTail.text)) return { case: 'older' }
    return { case: 'failed', words: ReadOutcome.failure(outcome) ?? '' }
  }

  // MARK: - The faces

  /** Everything the window draws. */
  face(): ServerWindowFace {
    return {
      title: this.title,
      subtitle: this.subtitle(),
      places: serverPlaces.map((place) => ({ place, title: serverPlaceTitles[place], keys: serverKeyOf(place), current: place === this.place })),
      place: this.place,
      server: this.serverFace(),
      devices: this.devicesFace(),
      apps: this.appsFace(),
      activity: this.activityFace(),
      audit: this.auditFace(),
      people: this.peopleFace(),
      said: this.said,
    }
  }

  private subtitle(): string {
    const server = this.status.case === 'read' ? this.status.value.server : undefined
    if (server?.state === 'running') return `on this Mac · ${server.address}`
    return 'on this Mac'
  }

  private fallbackOf<T>(read: Read<T>, place: ServerPlace): string | undefined {
    if (read.case === 'older') return fallbacks[place]
    if (read.case === 'failed') return read.words
    return undefined
  }

  /** Server: running or stopped, the service, how clients connect, and a change waiting for a restart. */
  serverFace(): ServerPlaceFace {
    const fallback = this.fallbackOf(this.status, 'server')
    if (fallback !== undefined) return { fallback, status: [], service: { facts: [], acts: [], line: '' }, connect: [], pending: [], acts: [], olderPlaces: this.olderPlaces() }
    const status = this.status.case === 'read' ? this.status.value : undefined
    const server = status?.server
    const running = server?.state === 'running'
    const service = this.service.case === 'read' ? this.service.value : undefined
    return {
      fallback: undefined,
      status: running && server ? this.runningFacts(server) : this.stoppedFacts(server),
      service: this.serviceFace(service, running),
      connect: this.connectFacts(server),
      pending: (server?.drift ?? []).map((drift) => ({ label: drift.field, value: `${drift.onDisk} in the file · ${drift.served} served`, note: drift.status === 'restart' ? `needs a restart${drift.why ? `: ${drift.why}` : ''}` : drift.status === 'held_by_flag' ? 'held by a flag it was started with' : 'applied at the next reload', tone: 'warning' as const })),
      acts: running ? [{ label: 'Reload', run: () => void this.reload() }] : [],
      olderPlaces: [],
    }
  }

  /** Each other place's fallback, as the window says it against an older apogee (`server:older`): the Server place's own is its line above them. */
  private olderPlaces(): Fact[] {
    if (this.status.case !== 'older') return []
    return serverPlaces.filter((place) => place !== 'server').map((place) => ({ label: serverPlaceTitles[place], value: fallbacks[place] }))
  }

  private runningFacts(server: ServedServer): Fact[] {
    const live = server.live
    return [
      { label: 'Status', value: 'Running', note: `since ${server.started.slice(11, 16)} today · apogee ${server.version}`, tone: 'accent' },
      { label: 'Address', value: server.address, note: server.tls ? 'TLS, pinned by each paired device' : 'no TLS' },
      { label: 'Who may connect', value: server.devicesOnly ? 'Paired devices and apps only' : 'Anyone who can reach it', note: server.allowRemote ? 'from other machines' : 'this Mac only' },
      { label: 'Models served', value: server.backends.map((backend) => `${backend.name}${backend.isDefault ? ' (default)' : ''}`).join(', '), note: server.backends.map((backend) => `${backend.name}: ${backend.state.replace(/_/g, ' ')}`).join(' · ') },
      { label: 'Tools', value: server.tools ? 'On' : 'Off' },
      ...(live ? [{ label: 'Now', value: `${plural(live.sessions, 'session')} · ${plural(live.open, 'connection')} · ${live.inFlight} answering`, note: 'this window’s own read is one of them' }] : []),
    ]
  }

  private stoppedFacts(server: ServedServer | undefined): Fact[] {
    return [
      { label: 'Status', value: 'Not running', note: server?.problem ? `its last record: ${server.problem}` : 'no server of this install answers', tone: 'warning' },
      ...(server ? [{ label: 'Last address', value: server.address, note: `started ${when(server.started, this.clock.now)} · apogee ${server.version}` }] : []),
    ]
  }

  private serviceFace(service: ServeService | undefined, running: boolean): ServerPlaceFace['service'] {
    if (!service || !service.installed) {
      return {
        facts: [{ label: 'Background service', value: 'Not installed', note: 'the server runs only while a prompt keeps it' }],
        acts: [{ label: 'Install as a background service', primary: true, run: () => void this.install() }],
        line: 'Or run apogee serve at a prompt.',
      }
    }
    return {
      facts: [
        { label: 'Background service', value: service.running ? 'Installed, running' : 'Installed, stopped', note: `launchd’s ${service.label}${service.pid !== undefined ? `, pid ${service.pid}` : ''}`, tone: service.running ? 'accent' : 'warning' },
        { label: 'Starts', value: service.starts },
        ...service.problems.map((problem) => ({ label: 'Problem', value: problem, tone: 'error' as const })),
      ],
      acts: running
        ? [
            { label: 'Restart…', run: () => this.ask('restart') },
            { label: 'Stop…', run: () => this.ask('stop') },
            { label: 'Remove…', run: () => this.ask('uninstall') },
          ]
        : [
            { label: 'Start', primary: true, run: () => void this.start() },
            { label: 'Remove…', run: () => this.ask('uninstall') },
          ],
      line: 'Quitting Apogee leaves the server running: launchd keeps it, not the app.',
    }
  }

  /** How clients connect: 62c's keys, each said with where it comes from; a change is `config set serve.<key>`, read back. */
  private connectFacts(server: ServedServer | undefined): Fact[] {
    if (this.config.case !== 'read') return []
    const config = this.config.value
    const from = (key: string): string => (config.source[key] === 'config' ? 'set in the config' : 'the default')
    const value = config.value
    const drifting = new Set((server?.drift ?? []).map((drift) => drift.field))
    const fact = (key: string, label: string, said: string): Fact => ({ label, value: said, note: drifting.has(`serve.${key}`) ? `${from(key)} · needs a restart` : from(key), ...(drifting.has(`serve.${key}`) ? { tone: 'warning' as const } : {}) })
    return [
      fact('bind', 'Listen on', value.bind === '0.0.0.0' ? 'Every network (0.0.0.0)' : value.bind),
      fact('port', 'Port', String(value.port)),
      fact('allow_remote', 'Other machines', value.allowRemote ? 'Allowed' : 'Not allowed'),
      fact('tls', 'TLS', value.tls),
      fact('devices_only', 'Paired devices only', value.devicesOnly ? 'Yes' : 'No'),
      fact('openai_door', 'OpenAI-compatible door', value.openaiDoor ? 'On' : 'Off'),
      fact('tools', 'Tools for callers', value.tools ? 'On' : 'Off'),
      fact('session_ttl', 'Idle sessions end after', `${value.sessionTtl} min`),
    ]
  }

  /** Devices: paired devices with whose, when and the admin mark; pending pairings with their expiry. */
  devicesFace(): DevicesFace {
    const fallback = this.fallbackOf(this.devices, 'devices')
    const list = this.devices.case === 'read' ? this.devices.value : undefined
    const now = this.clock.now
    return {
      fallback,
      rows: (list?.devices ?? []).map((device) => ({
        name: device.name,
        detail: `${device.person} · paired ${when(device.pairedAt, now)} · last seen ${when(device.lastSeen, now)}`,
        admin: device.admin,
        apps: list?.appsOn(device.name) ?? [],
        revoke: () => this.ask('revokeDevice', device.name),
        mark: () => this.ask('markAdmin', device.name),
      })),
      pending: (list?.pending ?? []).filter((row) => row.state === 'waiting').map((row) => ({ id: row.id, words: `Waiting to pair · expires ${when(row.expires, now)} · ${plural(row.attemptsLeft, 'try', 'tries')} left` })),
      empty: list && list.devices.length === 0 ? 'No device is paired. Pair one at this Mac: the code shows here, and nowhere else.' : '',
      pair: () => void this.openPair(),
      pairSheet: this.pairFace(),
    }
  }

  /** The pairing sheet: the code, the QR the app draws from the offer, where to connect, the expiry counted down from the CLI's own, then "Paired as". */
  pairFace(): PairFace {
    const offer = this.offer.case === 'read' ? this.offer.value : undefined
    if (this.offer.case === 'older') return { step: 'older', code: '', qr: false, where: '', pin: '', expiry: '', words: 'This apogee doesn’t pair devices yet: devices pair arrives with apogee 0.2.3.' }
    if (!offer) return { step: 'waiting', code: '', qr: false, where: '', pin: '', expiry: '', words: this.offer.case === 'failed' ? this.offer.words : 'Asking apogee for a code…' }
    const left = Math.max(0, Math.round((new Date(offer.expires).getTime() - this.clock.now.getTime()) / 1000))
    const expiry = left === 0 ? 'Expired: close this and pair again.' : `Expires in ${Math.floor(left / 60)}:${String(left % 60).padStart(2, '0')}`
    return {
      step: this.pairedAs === undefined ? 'waiting' : 'paired',
      code: offer.code,
      qr: offer.hasQr,
      where: `${offer.addresses.join(', ')} · port ${offer.port}`,
      pin: offer.pin,
      expiry,
      words: this.pairedAs === undefined ? 'On the other device, open Settings › Connections › Pair…, then type this code or show it the QR code. This sheet turns when apogee says the pairing is redeemed.' : `Paired as ${this.pairedAs}.`,
    }
  }

  /** Apps: each app, its device and person, its scope in plain words, and what it asks for beyond it. */
  appsFace(): AppsFace {
    const fallback = this.fallbackOf(this.apps, 'apps')
    const apps = this.apps.case === 'read' ? this.apps.value : []
    const scopeWords = (scope: AppScope): string => scopeParts.filter((part) => scope[part].length > 0).map((part) => `${scopePartWords[part].toLowerCase()}: ${scope[part].join(', ')}`).join(' · ') || 'nothing'
    return {
      fallback,
      rows: apps.map((app) => ({
        name: app.name,
        detail: `on ${app.device} · ${app.person} · last seen ${when(app.lastSeen, this.clock.now)}`,
        may: `May use ${scopeWords(app.scope)}`,
        asks: app.asksMore ? `Asks for: ${scopeWords(app.asksFor)}` : '',
        open: () => void this.openScope(app.name),
        revoke: () => this.ask('revokeApp', app.name),
      })),
      empty: this.apps.case === 'read' && apps.length === 0 ? 'No app is paired. An app pairs at this Mac with apogee apps pair, which says what it may and may not do before its code.' : '',
      scope: this.scopeFace(apps.find((app) => app.name === this.subject)),
    }
  }

  private scopeFace(app: PairedApp | undefined): ScopeFace | undefined {
    if (!app) return undefined
    const owner = this.people.case === 'read' ? this.people.value.find((person) => person.name === app.person) : undefined
    return {
      app: app.name,
      subtitle: `on ${app.device} · ${app.person}’s`,
      rows: scopeParts.map((part) => ({ part: scopePartWords[part], allowed: listed(app.scope[part]), asks: app.asksFor[part].length > 0 ? app.asksFor[part].join(', ') : '' })),
      ceiling: owner?.access ? `It can never pass ${app.person}’s access.` : app.person === 'Owner' ? 'The owner’s app: nothing caps it but what you approve.' : `It can never pass ${app.person}’s access.`,
      grant: app.asksMore ? () => void this.grantRequested(app.name) : undefined,
    }
  }

  /** Activity: who is connected now, what runs, and use per credential; metadata only, the honesty line beside it. */
  activityFace(): ActivityFace {
    const fallback = this.fallbackOf(this.activity, 'activity')
    const activity = this.activity.case === 'read' ? this.activity.value : undefined
    const billed = new Set((this.usage.case === 'read' ? this.usage.value.people : []).flatMap((person) => person.backends.filter((backend) => backend.billed).map((backend) => backend.name)))
    const now = this.clock.now
    return {
      fallback,
      since: activity ? `Since the server started, ${when(activity.since, now)}` : '',
      rows: (activity?.rows ?? []).map((row) => ({
        name: row.name,
        kind: row.kind === 'device' ? 'Device' : row.kind === 'app' ? 'App' : row.kind === 'admin' ? 'This Mac' : 'Unpaired',
        state: row.revoked ? 'revoked' : row.connected ? 'connected' : `last seen ${when(row.lastSeen, now)}`,
        connected: row.connected,
        running: [
          ...row.sessions.map((session) => `a session on ${session.backend}, ${plural(session.turns, 'turn')}, ${session.state}`),
          ...row.inFlight.filter((call) => call.state !== 'attached').map((call) => (call.state === 'queued' ? `a request queued on ${call.backend}${call.place !== undefined ? `, place ${call.place}` : ''}` : `a request ${call.state} on ${call.backend}`)),
        ],
        requests: `${row.requests.ok} answered · ${row.requests.refused} refused · ${row.requests.failed} failed · ${row.requests.cancelled} cancelled`,
        use: row.backends.map((backend) => ({ text: `${backend.name}: ${plural(backend.requests, 'request')}, ${tokens(backend.promptTokens + backend.completionTokens)}`, billed: billed.has(backend.name) })),
      })),
      honesty: honestyLine,
    }
  }

  /** Audit: newest first, who did what to what, filtered by who; kept 90 days, never what was asked. */
  auditFace(): AuditFace {
    const fallback = this.fallbackOf(this.audit, 'audit')
    const audit = this.audit.case === 'read' ? this.audit.value : undefined
    const now = this.clock.now
    const who = (entry: AuditEntry): string => (entry.actor.kind === 'local' ? 'You, at this Mac' : entry.actor.kind === 'device' ? `Device ${entry.actor.name}` : entry.actor.kind === 'app' ? `App ${entry.actor.name}` : entry.actor.name || entry.actor.kind)
    return {
      fallback,
      who: this.auditWho,
      keeps: audit ? `Kept ${audit.keepDays} days: who, what and when, never what was asked. Read-only; nothing here clears it.` : '',
      rows: (audit?.entries ?? [])
        .filter((entry) => this.auditWho === 'everyone' || entry.actor.kind === this.auditWho)
        .map((entry) => ({
          time: when(entry.time, now),
          who: who(entry),
          what: `${entry.action}${entry.target.length > 0 ? ` · ${entry.target.join(', ')}` : ''}`,
          outcome: entry.outcome === 'ok' ? 'done' : `${entry.outcome}${entry.reason ? `: ${entry.reason}` : ''}`,
          refused: entry.outcome !== 'ok',
          billed: entry.backend !== undefined && this.isBilled(entry.backend),
        })),
    }
  }

  private isBilled(backend: string): boolean {
    return this.usage.case === 'read' && this.usage.value.people.some((person) => person.backends.some((row) => row.name === backend && row.billed))
  }

  /** People: the owner first, then each member's preset, devices and apps, and use against their limit. */
  peopleFace(): PeopleFace {
    const fallback = this.people.case === 'older' ? fallbacks.people : this.fallbackOf(this.people, 'people')
    const people = this.people.case === 'read' ? this.people.value : []
    const usage = this.usage.case === 'read' ? this.usage.value.people : []
    return {
      fallback,
      rows: people.map((person) => {
        const used = usage.find((row) => row.id === person.id)
        return {
          name: person.name,
          standing: person.owner ? 'Owner · this Mac’s account' : `Member · ${presetWords(person.preset)}`,
          devices: `${listed(person.devices)}${person.apps.length > 0 ? ` · apps: ${person.apps.join(', ')}` : ''}`,
          use: used ? `${plural(used.requests, 'request')} this month${person.limit ? ` · ${usedOfLimit(used, person.limit)}` : ''}` : '',
          billed: person.cloud.length > 0,
          owner: person.owner,
          open: () => void this.openMember(person.name),
          remove: person.owner ? undefined : () => this.ask('removePerson', person.name),
        }
      }),
      honesty: honestyLine,
      add: 'Add a person by pairing their first device at this Mac.',
      member: this.memberFace(people.find((person) => person.name === this.subject), usage),
    }
  }

  private memberFace(person: Person | undefined, usage: readonly PersonUsage[]): MemberFace | undefined {
    if (!person || person.owner) return undefined
    const used = usage.find((row) => row.id === person.id)
    return {
      name: person.name,
      subtitle: `Member · ${presetWords(person.preset)} · its access, never its contents`,
      access: scopeParts.map((part) => ({ part: scopePartWords[part], value: listed(person.access?.[part] ?? []) })),
      devices: listed(person.devices),
      apps: listed(person.apps),
      kept: person.kept ? `${plural(person.kept.notes, 'note')} · ${plural(person.kept.collections, 'collection')} of their own` : 'nothing kept',
      cloud: person.cloud.length > 0 ? { granted: `The household key for ${person.cloud.join(', ')}`, limit: person.limit ?? 'no limit', used: used ? usedOfLimit(used, person.limit) : '' } : undefined,
    }
  }

  // MARK: - Confirms' words

  /** What a confirm says: what it does, and who it drops (62e's connected count, 59f's cascade). */
  confirmWords(kind: ServerConfirm): { readonly title: string; readonly body: string; readonly confirm: string; readonly destructive: boolean } {
    const connected = this.activity.case === 'read' ? this.activity.value.rows.filter((row) => row.connected && row.kind !== 'admin').length : undefined
    const dropping = connected === undefined ? 'Every device and app connected now is dropped.' : `${plural(connected, 'device or app', 'devices and apps')} connected now ${connected === 1 ? 'is' : 'are'} dropped.`
    const subject = this.subject
    const apps = this.devices.case === 'read' ? this.devices.value.appsOn(subject) : []
    switch (kind) {
      case 'stop':
        return { title: 'Stop the server?', body: `${dropping} It stays stopped until you start it, or until you next log in.`, confirm: 'Stop', destructive: true }
      case 'restart':
        return { title: 'Restart the server?', body: `${dropping} Each reconnects on its own; a change waiting for a restart applies.`, confirm: 'Restart', destructive: false }
      case 'uninstall':
        return { title: 'Remove the background service?', body: `${dropping} The server no longer starts at login. Your config, devices and people stay.`, confirm: 'Remove', destructive: true }
      case 'revokeDevice':
        return { title: `Revoke ${subject}?`, body: `It can’t reach this server again until it pairs again.${apps.length > 0 ? ` Its apps go with it: ${apps.join(', ')}.` : ''}`, confirm: 'Revoke', destructive: true }
      case 'revokeApp':
        return { title: `Revoke ${subject}?`, body: 'It can’t reach this server again until it pairs again at this Mac.', confirm: 'Revoke', destructive: true }
      case 'removePerson': {
        const person = this.people.case === 'read' ? this.people.value.find((row) => row.name === subject) : undefined
        return { title: `Remove ${subject}?`, body: `Their devices and apps are revoked: ${listed([...(person?.devices ?? []), ...(person?.apps ?? [])])}. What they keep stays on this Mac’s disk.`, confirm: 'Remove', destructive: true }
      }
      case 'markAdmin':
        return { title: `Let ${subject} administer this server?`, body: 'From that device someone could change the config, pair and revoke devices, and manage people, as you can at this Mac. Off by default; turn it off again here.', confirm: 'Allow', destructive: false }
    }
  }
}

/** A preset's words: Full, Family or Limited (63a). */
function presetWords(preset: string | undefined): string {
  return preset === undefined ? 'edited access' : preset.charAt(0).toUpperCase() + preset.slice(1)
}

/** Use against a limit, billed: `$1.62 of $5.00 a month`. */
function usedOfLimit(used: PersonUsage, limit: string | undefined): string {
  if (limit === undefined) return `$${used.cost.toFixed(2)} billed`
  return `$${used.cost.toFixed(2)} of ${limit}, billed`
}

export interface ServerPlaceFace {
  /** The place's fallback line against an older apogee, or a read's failure in the CLI's words. */
  readonly fallback: string | undefined
  readonly status: readonly Fact[]
  readonly service: { readonly facts: readonly Fact[]; readonly acts: readonly Act[]; readonly line: string }
  readonly connect: readonly Fact[]
  /** Each change in the file the server does not serve yet. */
  readonly pending: readonly Fact[]
  readonly acts: readonly Act[]
  /** Against an older apogee, every place's fallback, so the one board says each. */
  readonly olderPlaces: readonly Fact[]
}

export interface DevicesFace {
  readonly fallback: string | undefined
  readonly rows: ReadonlyArray<{ readonly name: string; readonly detail: string; readonly admin: boolean; readonly apps: readonly string[]; readonly revoke: () => void; readonly mark: () => void }>
  readonly pending: ReadonlyArray<{ readonly id: string; readonly words: string }>
  readonly empty: string
  readonly pair: () => void
  readonly pairSheet: PairFace
}

export interface PairFace {
  readonly step: 'waiting' | 'paired' | 'older'
  readonly code: string
  readonly qr: boolean
  readonly where: string
  readonly pin: string
  readonly expiry: string
  readonly words: string
}

export interface AppsFace {
  readonly fallback: string | undefined
  readonly rows: ReadonlyArray<{ readonly name: string; readonly detail: string; readonly may: string; readonly asks: string; readonly open: () => void; readonly revoke: () => void }>
  readonly empty: string
  readonly scope: ScopeFace | undefined
}

export interface ScopeFace {
  readonly app: string
  readonly subtitle: string
  readonly rows: ReadonlyArray<{ readonly part: string; readonly allowed: string; readonly asks: string }>
  readonly ceiling: string
  readonly grant: (() => void) | undefined
}

export interface ActivityFace {
  readonly fallback: string | undefined
  readonly since: string
  readonly rows: ReadonlyArray<{ readonly name: string; readonly kind: string; readonly state: string; readonly connected: boolean; readonly running: readonly string[]; readonly requests: string; readonly use: ReadonlyArray<{ readonly text: string; readonly billed: boolean }> }>
  readonly honesty: string
}

export interface AuditFace {
  readonly fallback: string | undefined
  readonly who: ServerWindowViewModel['auditWho']
  readonly keeps: string
  readonly rows: ReadonlyArray<{ readonly time: string; readonly who: string; readonly what: string; readonly outcome: string; readonly refused: boolean; readonly billed: boolean }>
}

export interface PeopleFace {
  readonly fallback: string | undefined
  readonly rows: ReadonlyArray<{ readonly name: string; readonly standing: string; readonly devices: string; readonly use: string; readonly billed: boolean; readonly owner: boolean; readonly open: () => void; readonly remove: (() => void) | undefined }>
  readonly honesty: string
  readonly add: string
  readonly member: MemberFace | undefined
}

export interface MemberFace {
  readonly name: string
  readonly subtitle: string
  readonly access: ReadonlyArray<{ readonly part: string; readonly value: string }>
  readonly devices: string
  readonly apps: string
  readonly kept: string
  readonly cloud: { readonly granted: string; readonly limit: string; readonly used: string } | undefined
}

export interface ServerWindowFace {
  readonly title: string
  readonly subtitle: string
  readonly places: ReadonlyArray<{ readonly place: ServerPlace; readonly title: string; readonly keys: string; readonly current: boolean }>
  readonly place: ServerPlace
  readonly server: ServerPlaceFace
  readonly devices: DevicesFace
  readonly apps: AppsFace
  readonly activity: ActivityFace
  readonly audit: AuditFace
  readonly people: PeopleFace
  readonly said: string
}
