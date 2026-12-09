import appsList from '../../../fixtures/business/reads/apps-list-handmade.json?raw'
import appsNone from '../../../fixtures/business/reads/apps-list-none.json?raw'
import auditList from '../../../fixtures/business/reads/audit-list-handmade.json?raw'
import configServe from '../../../fixtures/business/reads/config-get-serve-handmade.json?raw'
import configServeFresh from '../../../fixtures/business/reads/config-get-serve.json?raw'
import devicesList from '../../../fixtures/business/reads/devices-list-handmade.json?raw'
import devicesNone from '../../../fixtures/business/reads/devices-list-none.json?raw'
import devicesPair from '../../../fixtures/business/reads/devices-pair-handmade.json?raw'
import peopleList from '../../../fixtures/business/reads/people-list-handmade.json?raw'
import serveActivity from '../../../fixtures/business/reads/serve-activity-handmade.json?raw'
import serveReload from '../../../fixtures/business/reads/serve-reload-handmade.json?raw'
import serviceAbsent from '../../../fixtures/business/reads/serve-service-absent-handmade.json?raw'
import serviceInstalled from '../../../fixtures/business/reads/serve-service-installed-handmade.json?raw'
import statusNone from '../../../fixtures/business/reads/serve-status-none.json?raw'
import statusPending from '../../../fixtures/business/reads/serve-status-pending-handmade.json?raw'
import statusRunning from '../../../fixtures/business/reads/serve-status-running-handmade.json?raw'
import statusStopped from '../../../fixtures/business/reads/serve-status-stopped-handmade.json?raw'
import olderRefusal from '../../../fixtures/business/reads/server-older-refusal-handmade.err?raw'
import usage from '../../../fixtures/business/reads/usage-handmade.json?raw'
import { describe, expect, test } from 'vitest'
import { ReadDocument } from '../../../source/data/protocol/ReadDocument'
import {
  Activity,
  AppsList,
  AuditLog,
  DevicesList,
  PairingOffer,
  People,
  ReloadResult,
  ServeConfig,
  ServeService,
  ServeStatus,
  Usage,
  olderApogee,
  servesHere,
} from '../../../source/business/reads/Server'

const doc = (text: string): ReadDocument => {
  const read = ReadDocument.from(text)
  if (!read) throw new Error('not a document')
  return read
}

describe("the server window's documents, in the CLI's shapes (APP-10a)", () => {
  test('serve status: a running server, its address, TLS, devices only, its backends and who started it; none, and one whose pid is gone', () => {
    const running = ServeStatus.of(doc(statusRunning))
    expect(running.running).toBe(true)
    expect(running.server).toMatchObject({ state: 'running', address: 'https://studio.local:8080', port: 8080, tls: true, devicesOnly: true, allowRemote: true, started: '2026-11-14T08:30:00Z', version: '0.2.4', managedBy: 'com.quantumcompiler.apogee.serve' })
    expect(running.server?.backends).toEqual([
      { name: 'local', isDefault: true, state: 'loaded' },
      { name: 'claude', isDefault: false, state: 'nothing_to_load' },
    ])
    expect(running.server?.live).toEqual({ sessions: 2, open: 4, inFlight: 2, jobs: 0 })
    expect(running.server?.tools).toBe(true)
    expect(running.server?.drift).toEqual([])
    const none = ServeStatus.of(doc(statusNone))
    expect(none).toEqual({ running: false, server: undefined })
    const stale = ServeStatus.of(doc(statusStopped))
    expect(stale.running).toBe(false)
    expect(stale.server).toMatchObject({ state: 'stale', problem: 'its pid 4127 is gone' })
    expect(stale.server?.live).toBeUndefined()
  })

  test("serve status's drift: what the file holds that the server does not serve, a restart's said with why", () => {
    const pending = ServeStatus.of(doc(statusPending))
    expect(pending.server?.drift).toEqual([{ field: 'serve.port', onDisk: '8443', served: '8080', status: 'restart', why: 'the listener is bound at start' }])
    expect(pending.server?.lastReload).toEqual({ at: '2026-11-14T11:58:00Z', applied: ['serve.session_ttl'], needsRestart: ['serve.port'], heldByFlag: [] })
  })

  test('the background service: installed and running under launchd, or not installed; when it starts', () => {
    expect(ServeService.of(doc(serviceInstalled))).toMatchObject({ installed: true, running: true, loaded: true, pid: 4127, label: 'com.quantumcompiler.apogee.serve', starts: 'at login, not at boot: a Mac that must serve after a power cut needs automatic login', problems: [] })
    expect(ServeService.of(doc(serviceAbsent))).toMatchObject({ installed: false, running: false, pid: undefined })
  })

  test("how clients connect: every key of the config's serve section and whether the file or the default says it", () => {
    const set = ServeConfig.of(doc(configServe))
    expect(set.value).toMatchObject({ bind: '0.0.0.0', port: 8080, allowRemote: true, tls: 'auto', devicesOnly: true, openaiDoor: true, tools: true, sessionTtl: 60 })
    expect(set.source.bind).toBe('config')
    expect(set.source.port).toBe('default')
    const fresh = ServeConfig.of(doc(configServeFresh))
    expect(fresh.value).toMatchObject({ bind: '127.0.0.1', allowRemote: false, devicesOnly: false })
  })

  test('a reload: what applied now and what waits for a restart', () => {
    expect(ReloadResult.of(doc(serveReload))).toEqual({ at: '2026-11-14T11:58:00Z', applied: ['serve.session_ttl'], needsRestart: ['serve.port'], heldByFlag: [] })
  })

  test("devices: each paired device's name, whose, when paired and last seen, the admin mark; apps left to their own list; pending pairings with their expiry; none", () => {
    const devices = DevicesList.of(doc(devicesList))
    expect(devices.devices.map((device) => [device.name, device.person, device.admin])).toEqual([
      ['laptop', 'Owner', true],
      ['Ada’s iPad', 'Ada', false],
      ['Sam’s phone', 'Sam', false],
    ])
    expect(devices.devices[0]).toMatchObject({ pairedAt: '2026-11-02T19:14:08Z', lastSeen: '2026-11-14T11:58:41Z', adminSince: '2026-11-03T09:00:12Z' })
    expect(devices.appsOn('laptop')).toEqual(['Notes Helper'])
    expect(devices.pending).toEqual([{ id: '25890f36', kind: 'device', created: '2026-11-14T11:57:00Z', expires: '2026-11-14T12:07:00Z', attemptsLeft: 5, state: 'waiting', pairedAs: undefined }])
    expect(DevicesList.of(doc(devicesNone))).toMatchObject({ devices: [], pending: [] })
  })

  test("a pairing offer: the code, its expiry, the addresses, port and pin, and whether a QR payload came; the secret is never kept", () => {
    const offer = PairingOffer.of(doc(devicesPair))
    expect(offer).toEqual({ code: 'K7M2Q-8XR4T', expires: '2026-11-14T12:10:00Z', addresses: ['192.168.1.20'], port: 8080, pin: 'sha256//q3Zt0Hc1n5Yp8VdKfQ2mR7wS4xJ9bLuE6aTgNoP1iC0=', hasQr: true, pendingId: '9d41c7a2' })
    expect(JSON.stringify(offer)).not.toContain('5QW8JH2NMC7R3TYV6PBX9KDF4G')
  })

  test('apps: each app, the device it runs on and whose, its scope, what it asked for and what is still asked', () => {
    const apps = AppsList.of(doc(appsList))
    expect(apps.apps.map((app) => [app.name, app.device, app.person])).toEqual([
      ['Notes Helper', 'laptop', 'Owner'],
      ['Recipe Reader', 'Ada’s iPad', 'Ada'],
    ])
    expect(apps.apps[0]?.scope.backends).toEqual(['local'])
    expect(apps.apps[0]?.asksFor).toEqual({ backends: ['claude'], collections: [], tools: ['write'], commands: [], tasks: ['goal'] })
    expect(apps.apps[0]?.asksMore).toBe(true)
    expect(apps.apps[1]?.asksMore).toBe(false)
    expect(AppsList.of(doc(appsNone)).apps).toEqual([])
  })

  test('activity: a row per credential, connected or not, what runs, requests by outcome, tokens per backend', () => {
    const activity = Activity.of(doc(serveActivity))
    expect(activity.since).toBe('2026-11-14T08:30:00Z')
    expect(activity.rows.map((row) => [row.key, row.connected, row.inFlight.map((call) => call.state)])).toEqual([
      ['device:laptop', true, ['attached']],
      ['device:Ada’s iPad', true, ['queued']],
      ['app:Notes Helper', false, []],
      ['device:Sam’s phone', false, []],
    ])
    expect(activity.rows[1]?.inFlight[0]).toMatchObject({ route: '/v1/harness/run', backend: 'claude', place: 1 })
    expect(activity.rows[0]?.requests).toEqual({ ok: 41, refused: 0, failed: 1, cancelled: 2 })
    expect(activity.rows[1]?.backends.map((backend) => [backend.name, backend.requests, backend.promptTokens + backend.completionTokens])).toEqual([
      ['local', 6, 9580],
      ['claude', 3, 5090],
    ])
  })

  test('the audit log: newest first, who, through which door, what, to what, how it ended; how long it keeps', () => {
    const audit = AuditLog.of(doc(auditList))
    expect(audit.keepDays).toBe(90)
    expect(audit.entries).toHaveLength(8)
    expect(audit.entries[0]).toMatchObject({ time: '2026-11-14T11:58:00.412Z', actor: { kind: 'local', name: 'owner' }, door: 'cli', action: 'serve reload', outcome: 'ok' })
    expect(audit.entries[2]).toMatchObject({ actor: { kind: 'device', name: 'Ada’s iPad' }, door: 'harness', backend: 'claude', target: ['claude'] })
    expect(audit.entries[3]).toMatchObject({ actor: { kind: 'app', name: 'Notes Helper' }, outcome: 'refused', reason: 'scope' })
  })

  test("people: the owner first, then each member's preset, access, devices and apps, what they keep as counts, the cloud grant and its limit", () => {
    const people = People.of(doc(peopleList))
    expect(people.map((person) => [person.name, person.owner, person.preset])).toEqual([
      ['Owner', true, undefined],
      ['Ada', false, 'family'],
      ['Sam', false, 'limited'],
    ])
    expect(people[1]).toMatchObject({ devices: ['Ada’s iPad'], apps: ['Recipe Reader'], kept: { notes: 23, collections: 1, collectionsBytes: 1843200 }, cloud: ['claude'], limit: '$5.00 a month' })
    expect(people[1]?.access?.backends).toEqual(['local', 'claude'])
    expect(people[2]?.limit).toBeUndefined()
  })

  test("usage: each person's requests and tokens, their billed backends marked, what is left of a limit", () => {
    const used = Usage.of(doc(usage))
    expect(used.period).toEqual({ start: '2026-11-01', end: '2026-12-01' })
    expect(used.people.map((person) => [person.name, person.requests, person.remaining])).toEqual([
      ['Owner', 214, undefined],
      ['Ada', 61, 3.38],
      ['Sam', 8, undefined],
    ])
    expect(used.people[1]?.backends.map((backend) => [backend.name, backend.billed, backend.cost])).toEqual([
      ['claude', true, 1.62],
      ['local', false, 0],
    ])
  })

  test("an older apogee: the CLI's own refusal of a word it lacks (exit 109) is read as older, any other failure is not", () => {
    expect(olderApogee(109, olderRefusal)).toBe(true)
    expect(olderApogee(1, olderRefusal)).toBe(false)
    expect(olderApogee(109, 'something else')).toBe(false)
  })

  test('this Mac serves when a server runs, the service is installed, or the config holds a serve section of its own', () => {
    const fresh = ServeConfig.of(doc(configServeFresh))
    const set = ServeConfig.of(doc(configServe))
    const none = ServeStatus.of(doc(statusNone))
    const running = ServeStatus.of(doc(statusRunning))
    const absent = ServeService.of(doc(serviceAbsent))
    const installed = ServeService.of(doc(serviceInstalled))
    expect(servesHere(none, absent, fresh)).toBe(false)
    expect(servesHere(running, absent, fresh)).toBe(true)
    expect(servesHere(none, installed, fresh)).toBe(true)
    expect(servesHere(none, absent, set)).toBe(true)
  })
})
