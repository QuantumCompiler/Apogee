import { JSONValue } from '../../data/protocol/JSONValue'
import type { JSONObject } from '../../data/protocol/JSONValue'
import type { ReadDocument } from '../../data/protocol/ReadDocument'

/**
 * The documents the Apogee Server window reads (the Apple apps' APP-10a,
 * drawn here first), each in the shape the CLI's tracks 62 and 63 print over
 * the pipes: `serve status`, `serve service status`, `config get serve`,
 * `serve reload`, `devices list`, `devices pair`, `apps list`, `serve
 * activity`, `audit list`, `people list` and `usage`, all with
 * `--output-format json` (`reference/cli/machine-mode.md`). Metadata only:
 * none of these keeps a token, a hash or a pairing secret, and the one code
 * the window shows is the offer's own, on the pairing sheet. The Mac keeps
 * these in 10b's Business module; the design reads them beside its others.
 */

const obj = (value: JSONValue | undefined): JSONObject => JSONValue.object(value) ?? {}
const str = (value: JSONValue | undefined): string | undefined => JSONValue.string(value)
const num = (value: JSONValue | undefined): number | undefined => JSONValue.number(value)
const bool = (value: JSONValue | undefined): boolean => JSONValue.bool(value) ?? false
const strings = (value: JSONValue | undefined): string[] => (JSONValue.array(value) ?? []).flatMap((each) => (typeof each === 'string' ? [each] : []))
/** A drift's served or on-disk value as words: a string as it is, anything else as JSON. */
const said = (value: JSONValue | undefined): string => (typeof value === 'string' ? value : JSON.stringify(value ?? null))

/** A reload, as `serve reload` and the record's `last_reload` say it. */
export interface ReloadResult {
  readonly at: string
  readonly applied: readonly string[]
  readonly needsRestart: readonly string[]
  readonly heldByFlag: readonly string[]
}

export const ReloadResult = {
  fromValue(value: JSONValue | undefined): ReloadResult | undefined {
    const reload = JSONValue.object(value)
    if (!reload) return undefined
    return { at: str(reload.at) ?? '', applied: strings(reload.applied), needsRestart: strings(reload.needs_restart), heldByFlag: strings(reload.held_by_flag) }
  },
  of(document: ReadDocument): ReloadResult | undefined {
    return ReloadResult.fromValue(document.value)
  },
}

/** One field the file holds that the server does not serve (62b): a reload applies it, a flag holds it, or a restart does. */
export interface Drift {
  readonly field: string
  readonly onDisk: string
  readonly served: string
  readonly status: 'unapplied' | 'held_by_flag' | 'restart' | string
  readonly why?: string
}

/** One running server of this install (62a), as the window draws it. */
export interface ServedServer {
  readonly state: 'running' | 'stale' | 'unresponsive' | string
  readonly problem?: string
  readonly address: string
  readonly port: number
  readonly tls: boolean
  readonly allowRemote: boolean
  readonly devicesOnly: boolean
  readonly tools: boolean
  readonly started: string
  readonly version: string
  /** The service's label when launchd started it (62d), else `undefined`: started at a prompt. */
  readonly managedBy?: string
  readonly backends: ReadonlyArray<{ readonly name: string; readonly isDefault: boolean; readonly state: string }>
  /** What it is doing now, the server's own `GET /v1/admin/status`; `undefined` when it did not answer. */
  readonly live?: { readonly sessions: number; readonly open: number; readonly inFlight: number; readonly jobs: number }
  readonly drift: readonly Drift[]
  readonly lastReload?: ReloadResult
}

/** `serve status`: whether a server of this install runs, and the first one's record. */
export interface ServeStatus {
  readonly running: boolean
  readonly server: ServedServer | undefined
}

export const ServeStatus = {
  of(document: ReadDocument): ServeStatus {
    const first = JSONValue.object((JSONValue.array(document.value.servers) ?? [])[0])
    if (!first) return { running: bool(document.value.running), server: undefined }
    const record = obj(first.record)
    const address = obj(record.address)
    const flags = obj(record.flags)
    const live = JSONValue.object(first.live)
    const backends = (JSONValue.array(live?.backends) ?? []).map((each) => {
      const backend = obj(each)
      return { name: str(backend.name) ?? '', isDefault: bool(backend.default), state: str(backend.state) ?? '' }
    })
    const served = (JSONValue.array(obj(record.backends).served) ?? []).flatMap((name) => (typeof name === 'string' ? [{ name, isDefault: name === str(obj(record.backends).default), state: '' }] : []))
    const drift = (JSONValue.array(first.drift) ?? []).map((each): Drift => {
      const entry = obj(each)
      const why = str(entry.why)
      return { field: str(entry.field) ?? '', onDisk: said(entry.on_disk), served: said(entry.served), status: str(entry.status) ?? '', ...(why === undefined ? {} : { why }) }
    })
    const problem = str(first.problem)
    const managedBy = str(record.managed_by)
    const lastReload = ReloadResult.fromValue(record.last_reload)
    const server: ServedServer = {
      state: str(first.state) ?? (live ? 'running' : 'stale'),
      ...(problem === undefined ? {} : { problem }),
      address: str(address.url) ?? '',
      port: num(address.port) ?? 0,
      tls: str(address.scheme) === 'https',
      allowRemote: bool(flags.allow_remote),
      devicesOnly: bool(flags.devices_only),
      tools: bool(flags.tools),
      started: str(record.started) ?? '',
      version: str(record.version) ?? '',
      ...(managedBy === undefined ? {} : { managedBy }),
      backends: backends.length > 0 ? backends : served,
      ...(live
        ? {
            live: {
              sessions: num(obj(live.sessions).live) ?? 0,
              open: num(obj(live.connections).open) ?? 0,
              inFlight: num(obj(live.connections).in_flight) ?? 0,
              jobs: num(obj(live.jobs).running) ?? 0,
            },
          }
        : {}),
      drift,
      ...(lastReload === undefined ? {} : { lastReload }),
    }
    return { running: bool(document.value.running), server }
  },
}

/** `serve service status` (62d): the server as a launchd user agent. */
export interface ServeService {
  readonly label: string
  readonly supported: boolean
  readonly installed: boolean
  readonly loaded: boolean
  readonly running: boolean
  readonly pid: number | undefined
  readonly log: string
  readonly starts: string
  readonly problems: readonly string[]
}

export const ServeService = {
  of(document: ReadDocument): ServeService {
    const value = document.value
    return {
      label: str(value.label) ?? '',
      supported: bool(value.supported),
      installed: bool(value.installed),
      loaded: bool(value.loaded),
      running: bool(value.running),
      pid: JSONValue.int(value.pid),
      log: str(value.log) ?? '',
      starts: str(value.starts) ?? '',
      problems: strings(value.problems),
    }
  },
}

/** `config get serve` (62c): how clients connect, as a bare `serve` would start. */
export interface ServeConfig {
  readonly value: {
    readonly bind: string
    readonly port: number
    readonly allowRemote: boolean
    readonly tls: string
    readonly devicesOnly: boolean
    readonly openaiDoor: boolean
    readonly tools: boolean
    readonly sessionTtl: number
  }
  /** For each key, `config` (the file) or `default`, by the CLI's key name. */
  readonly source: Readonly<Record<string, string>>
}

export const ServeConfig = {
  of(document: ReadDocument): ServeConfig {
    const value = obj(document.value.value)
    const source = Object.fromEntries(Object.entries(obj(document.value.source)).map(([key, from]) => [key, str(from) ?? '']))
    return {
      value: {
        bind: str(value.bind) ?? '',
        port: num(value.port) ?? 0,
        allowRemote: bool(value.allow_remote),
        tls: str(value.tls) ?? '',
        devicesOnly: bool(value.devices_only),
        openaiDoor: bool(value.openai_door),
        tools: bool(value.tools),
        sessionTtl: num(value.session_ttl) ?? 0,
      },
      source,
    }
  },
}

/** A scope in 59f's `AppScope` shape: what an app or a person may use, part by part. */
export interface AppScope {
  readonly backends: readonly string[]
  readonly collections: readonly string[]
  readonly tools: readonly string[]
  readonly commands: readonly string[]
  readonly tasks: readonly string[]
}

export const scopeParts = ['backends', 'collections', 'tools', 'commands', 'tasks'] as const

export const AppScope = {
  of(value: JSONValue | undefined): AppScope {
    const scope = obj(value)
    return { backends: strings(scope.backends), collections: strings(scope.collections), tools: strings(scope.tools), commands: strings(scope.commands), tasks: strings(scope.tasks) }
  },
  isEmpty(scope: AppScope): boolean {
    return scopeParts.every((part) => scope[part].length === 0)
  },
}

/** Whose a device or an app is (63a): the owner's when it names nobody. */
const whose = (value: JSONValue | undefined): string => {
  const person = obj(value)
  return bool(person.owner) || str(person.name) === undefined ? 'Owner' : (str(person.name) ?? 'Owner')
}

/** A paired device (59a, 62g). */
export interface PairedDevice {
  readonly name: string
  readonly person: string
  readonly pairedAt: string
  readonly lastSeen: string
  readonly admin: boolean
  readonly adminSince?: string
}

/** A pairing waiting to be redeemed (62h): never its code. */
export interface PendingPairing {
  readonly id: string
  readonly kind: string
  readonly created: string
  readonly expires: string
  readonly attemptsLeft: number
  readonly state: string
  readonly pairedAs: string | undefined
}

const pendingOf = (value: JSONValue | undefined): PendingPairing => {
  const row = obj(value)
  return { id: str(row.id) ?? '', kind: str(row.kind) ?? '', created: str(row.created) ?? '', expires: str(row.expires) ?? '', attemptsLeft: num(row.attempts_left) ?? 0, state: str(row.state) ?? '', pairedAs: str(row.paired_as) }
}

/** `devices list`: the paired devices (its app rows set apart, each by the device it runs on), and the pending pairings. */
export interface DevicesList {
  readonly devices: readonly PairedDevice[]
  readonly pending: readonly PendingPairing[]
  /** The apps recorded on a device, by name: what revoking it takes with it (59f). */
  appsOn(device: string): string[]
}

export const DevicesList = {
  of(document: ReadDocument): DevicesList {
    const rows = (document.entries ?? []).map(obj)
    const devices = rows
      .filter((row) => str(row.kind) !== 'app')
      .map((row): PairedDevice => {
        const adminSince = str(row.admin_since)
        return { name: str(row.name) ?? '', person: whose(row.person), pairedAt: str(row.paired_at) ?? '', lastSeen: str(row.last_seen) ?? '', admin: bool(row.admin), ...(adminSince === undefined ? {} : { adminSince }) }
      })
    const apps = rows.filter((row) => str(row.kind) === 'app')
    return {
      devices,
      pending: (JSONValue.array(document.value.pending) ?? []).map(pendingOf).filter((row) => row.kind === 'device'),
      appsOn: (device) => apps.filter((row) => str(row.device) === device).map((row) => str(row.name) ?? ''),
    }
  },
}

/** `devices pair` (59a, 62h): the offer the pairing sheet draws. The secret stays in the QR code the app draws; it is never kept here. */
export interface PairingOffer {
  readonly code: string
  readonly expires: string
  readonly addresses: readonly string[]
  readonly port: number
  readonly pin: string
  /** Whether the offer carried 62h's `qr_payload`, which the app draws as the QR code. */
  readonly hasQr: boolean
  readonly pendingId: string
}

export const PairingOffer = {
  of(document: ReadDocument): PairingOffer | undefined {
    if (document.object !== 'device.pairing_offer') return undefined
    const value = document.value
    return {
      code: str(value.code) ?? '',
      expires: str(value.expires_at) ?? str(value.expires) ?? '',
      addresses: strings(value.addresses),
      port: num(value.port) ?? 0,
      pin: str(value.pin) ?? '',
      hasQr: str(value.qr_payload) !== undefined,
      pendingId: str(obj(value.pending).id) ?? '',
    }
  },
}

/** A paired app (59f, 62h): its scope beside what it asked for. */
export interface PairedApp {
  readonly name: string
  readonly device: string
  readonly person: string
  readonly pairedAt: string
  readonly lastSeen: string
  readonly scope: AppScope
  readonly requested: AppScope | undefined
  readonly asksFor: AppScope
  readonly asksMore: boolean
}

export const AppsList = {
  of(document: ReadDocument): { readonly apps: readonly PairedApp[] } {
    return {
      apps: (document.entries ?? []).map(obj).map((row): PairedApp => {
        const asksFor = AppScope.of(row.asks_for)
        return {
          name: str(row.name) ?? '',
          device: str(row.device) ?? '',
          person: whose(row.person),
          pairedAt: str(row.paired_at) ?? '',
          lastSeen: str(row.last_seen) ?? '',
          scope: AppScope.of(row.scope),
          requested: JSONValue.object(row.requested) ? AppScope.of(row.requested) : undefined,
          asksFor,
          asksMore: !AppScope.isEmpty(asksFor),
        }
      }),
    }
  },
}

/** A request being answered for a credential: its route, backend, state and, queued, its place. */
export interface InFlight {
  readonly method: string
  readonly route: string
  readonly backend: string
  readonly state: string
  readonly place?: number
  readonly started: string
}

/** One credential's row of `serve activity` (62e): metadata only. */
export interface ActivityRow {
  readonly key: string
  readonly kind: string
  readonly name: string
  readonly revoked: boolean
  readonly connected: boolean
  readonly lastSeen: string
  readonly inFlight: readonly InFlight[]
  readonly sessions: ReadonlyArray<{ readonly backend: string; readonly turns: number; readonly state: string }>
  readonly requests: { readonly ok: number; readonly refused: number; readonly failed: number; readonly cancelled: number }
  readonly backends: ReadonlyArray<{ readonly name: string; readonly requests: number; readonly promptTokens: number; readonly completionTokens: number }>
}

export const Activity = {
  of(document: ReadDocument): { readonly since: string; readonly rows: readonly ActivityRow[] } {
    return {
      since: str(document.value.since) ?? '',
      rows: (JSONValue.array(document.value.rows) ?? []).map(obj).map((row): ActivityRow => {
        const requests = obj(row.requests)
        return {
          key: str(row.key) ?? '',
          kind: str(row.kind) ?? '',
          name: str(row.name) ?? str(row.key) ?? '',
          revoked: bool(row.revoked),
          connected: bool(row.connected),
          lastSeen: str(row.last_seen) ?? '',
          inFlight: (JSONValue.array(row.in_flight) ?? []).map(obj).map((call): InFlight => {
            const place = num(call.place)
            return { method: str(call.method) ?? '', route: str(call.route) ?? '', backend: str(call.backend) ?? '', state: str(call.state) ?? '', ...(place === undefined ? {} : { place }), started: str(call.started) ?? '' }
          }),
          sessions: (JSONValue.array(row.sessions) ?? []).map(obj).map((session) => ({ backend: str(session.backend) ?? '', turns: num(session.turns) ?? 0, state: str(session.state) ?? '' })),
          requests: { ok: num(requests.ok) ?? 0, refused: num(requests.refused) ?? 0, failed: num(requests.failed) ?? 0, cancelled: num(requests.cancelled) ?? 0 },
          backends: (JSONValue.array(row.backends) ?? []).map(obj).map((backend) => ({
            name: str(backend.name) ?? '',
            requests: num(backend.requests) ?? 0,
            promptTokens: num(backend.prompt_tokens) ?? 0,
            completionTokens: num(backend.completion_tokens) ?? 0,
          })),
        }
      }),
    }
  },
}

/** One audit entry (62f): who, through which door, what, to what, and how it ended -- names and outcomes, never contents. */
export interface AuditEntry {
  readonly time: string
  readonly actor: { readonly kind: string; readonly name: string }
  readonly door: string
  readonly action: string
  readonly target: readonly string[]
  readonly outcome: string
  readonly reason?: string
  readonly backend?: string
}

export const AuditLog = {
  of(document: ReadDocument): { readonly keepDays: number; readonly entries: readonly AuditEntry[] } {
    return {
      keepDays: num(document.value.keep_days) ?? 0,
      entries: (JSONValue.array(document.value.entries) ?? []).map(obj).map((entry): AuditEntry => {
        const actor = obj(entry.actor)
        const reason = str(entry.reason)
        const backend = str(entry.backend)
        return {
          time: str(entry.time) ?? '',
          actor: { kind: str(actor.kind) ?? '', name: str(actor.name) ?? str(actor.person) ?? str(actor.peer) ?? '' },
          door: str(entry.door) ?? '',
          action: str(entry.action) ?? '',
          target: strings(entry.target),
          outcome: str(entry.outcome) ?? '',
          ...(reason === undefined ? {} : { reason }),
          ...(backend === undefined ? {} : { backend }),
        }
      }),
    }
  },
}

/** A person on the server (63a, 63c, 63f): metadata and counts, never what they keep. */
export interface Person {
  readonly id: string
  readonly name: string
  readonly owner: boolean
  readonly preset: string | undefined
  readonly access: AppScope | undefined
  readonly devices: readonly string[]
  readonly apps: readonly string[]
  readonly kept: { readonly notes: number; readonly collections: number; readonly collectionsBytes: number } | undefined
  /** The cloud backends granted them, billed to the owner's key. */
  readonly cloud: readonly string[]
  /** The limit in the CLI's words (`$5.00 a month`), or `undefined` for none. */
  readonly limit: string | undefined
}

export const People = {
  of(document: ReadDocument): readonly Person[] {
    return (document.entries ?? []).map(obj).map((row): Person => {
      const kept = JSONValue.object(row.kept)
      return {
        id: str(row.id) ?? '',
        name: str(row.name) ?? '',
        owner: bool(row.owner),
        preset: str(row.preset),
        access: JSONValue.object(row.access) ? AppScope.of(row.access) : undefined,
        devices: strings(row.devices),
        apps: strings(row.apps),
        kept: kept ? { notes: num(kept.notes) ?? 0, collections: num(kept.collections) ?? 0, collectionsBytes: num(kept.collections_bytes) ?? 0 } : undefined,
        cloud: strings(row.cloud),
        limit: str(obj(row.limit).text),
      }
    })
  },
}

/** One person's use this period (63c): requests, tokens, each backend's with whether it is billed, and what is left of a limit. */
export interface PersonUsage {
  readonly id: string
  readonly name: string
  readonly requests: number
  readonly tokens: number
  readonly cost: number
  readonly remaining: number | undefined
  readonly refusals: number
  readonly backends: ReadonlyArray<{ readonly name: string; readonly billed: boolean; readonly requests: number; readonly tokens: number; readonly cost: number }>
}

export const Usage = {
  of(document: ReadDocument): { readonly period: { readonly start: string; readonly end: string }; readonly people: readonly PersonUsage[] } {
    const period = obj(document.value.period)
    return {
      period: { start: str(period.start) ?? '', end: str(period.end) ?? '' },
      people: (JSONValue.array(document.value.people) ?? []).map(obj).map((row): PersonUsage => {
        const used = obj(row.used)
        return {
          id: str(row.id) ?? '',
          name: str(row.name) ?? '',
          requests: num(used.requests) ?? 0,
          tokens: (num(used.prompt_tokens) ?? 0) + (num(used.completion_tokens) ?? 0),
          cost: num(used.cost) ?? 0,
          remaining: num(row.remaining),
          refusals: num(row.refusals) ?? 0,
          backends: (JSONValue.array(row.by_backend) ?? []).map(obj).map((backend) => ({
            name: str(backend.backend) ?? '',
            billed: bool(backend.metered),
            requests: num(backend.requests) ?? 0,
            tokens: (num(backend.prompt_tokens) ?? 0) + (num(backend.completion_tokens) ?? 0),
            cost: num(backend.cost) ?? 0,
          })),
        }
      }),
    }
  },
}

/** Whether a failed read is an apogee older than the word it ran: the CLI's own refusal, exit 109 and "not expected". */
export function olderApogee(exit: number, stderr: string): boolean {
  return exit === 109 && stderr.includes('The following arguments were not expected')
}

/**
 * Whether this Mac serves (62a's meaning, the window's way in): a server of
 * this install runs, the background service is installed, or the config
 * holds a `serve` section of its own -- the person's first opt-in, made at a
 * prompt, never by the app.
 */
export function servesHere(status: ServeStatus, service: ServeService | undefined, config: ServeConfig | undefined): boolean {
  if (status.running || status.server !== undefined) return true
  if (service?.installed === true) return true
  return config !== undefined && Object.values(config.source).some((from) => from === 'config')
}
