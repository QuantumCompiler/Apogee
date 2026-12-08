import { readdirSync, readFileSync } from 'node:fs'
import { join } from 'node:path'
import { describe, expect, test } from 'vitest'
import { serverPreview, setUpServer } from '../../../source/presentation/server/Previews/ServerPreview'
import { serverStarts, serverWorldOf } from '../../../source/presentation/server/Previews/ServerWorlds'
import type { ServerStart } from '../../../source/presentation/server/Previews/ServerWorlds'
import { serverKeyLines, serverKeyOf, serverPlaceFor, serverPlaces, serverWindowKeys, serverWindowLine } from '../../../source/presentation/server/ViewModels/ServerKeys'
import { apogeeMenu, fallbacks, honestyLine } from '../../../source/presentation/server/ViewModels/ServerWindowViewModel'

/** The window opened at `route`'s start, its reads made. */
async function opened(route: string, more: Partial<ServerStart> = {}) {
  const start = { ...serverStarts[route]!, ...more }
  const preview = serverPreview(start)
  await setUpServer(preview.model, start)
  return preview
}

const press = (digit: string, modifiers: { meta?: boolean; alt?: boolean; shift?: boolean; ctrl?: boolean } = {}) => ({ code: `Digit${digit}`, metaKey: modifiers.meta ?? false, altKey: modifiers.alt ?? false, shiftKey: modifiers.shift ?? false, ctrlKey: modifiers.ctrl ?? false })

describe('the server window’s keys and its way in (APP-10a)', () => {
  test('⌘1–⌘6 go to the six places in order; nothing else does', () => {
    expect(serverPlaces).toEqual(['server', 'devices', 'apps', 'activity', 'audit', 'people'])
    serverPlaces.forEach((place, index) => {
      expect(serverKeyOf(place)).toBe(`⌘${index + 1}`)
      expect(serverPlaceFor(press(String(index + 1), { meta: true }))).toBe(place)
    })
    expect(serverPlaceFor(press('7', { meta: true }))).toBeUndefined()
    expect(serverPlaceFor(press('1'))).toBeUndefined()
    expect(serverPlaceFor(press('1', { meta: true, shift: true }))).toBeUndefined()
    expect(serverWindowKeys).toBe('⌥⌘S')
    expect(serverWindowLine).toBe('Apogee Server window, on the Mac that serves')
    expect(serverKeyLines).toEqual([{ label: 'Server, Devices, Apps, Activity, Audit, People, in the server window', keys: '⌘1 – ⌘6' }])
  })

  test('the Apogee menu offers Apogee Server… on ⌥⌘S only on the Mac that serves', () => {
    expect(apogeeMenu(true).find((item) => item.server)).toEqual({ label: 'Apogee Server…', keys: '⌥⌘S', server: true })
    expect(apogeeMenu(false).some((item) => item.label.startsWith('Apogee Server'))).toBe(false)
  })

  test('the running, stopped and pending worlds serve; an older apogee does not', async () => {
    expect((await opened('server')).model.serves).toBe(true)
    expect((await opened('server:stopped')).model.serves).toBe(true)
    expect((await opened('server:pending')).model.serves).toBe(true)
    expect((await opened('server:older')).model.serves).toBe(false)
  })

  test('every server preset has a world; the menu’s is the running one', () => {
    expect(Object.keys(serverStarts)).toHaveLength(12)
    expect(serverWorldOf('server:menu')).toBe('running')
    expect(serverWorldOf('settings')).toBeUndefined()
  })
})

describe('the Server place (APP-10a)', () => {
  test('running: its state, its service with Restart, Stop and Remove, and how clients connect', async () => {
    const face = (await opened('server')).model.face()
    expect(face.title).toBe('Apogee Server')
    expect(face.server.fallback).toBeUndefined()
    expect(face.server.status.length).toBeGreaterThan(0)
    expect(face.server.service.acts.map((act) => act.label)).toEqual(['Restart…', 'Stop…', 'Remove…'])
    expect(face.server.connect.length).toBeGreaterThan(0)
    expect(face.server.pending).toEqual([])
  })

  test('pending: the change waiting for a restart, the record beside the config', async () => {
    const face = (await opened('server:pending')).model.face()
    expect(face.server.pending.length).toBeGreaterThan(0)
    expect(JSON.stringify(face.server.pending)).toContain('8443')
  })

  test('stopped: the stale record’s problem, and Install offered', async () => {
    const face = (await opened('server:stopped')).model.face()
    expect(JSON.stringify(face.server.status)).toContain('4127')
    expect(face.server.service.acts.map((act) => act.label)).toContain('Install as a background service')
  })

  test('an older apogee: every place draws its fallback, naming its release, never an empty place', async () => {
    const { model } = await opened('server:older')
    expect(model.face().server.fallback).toBe(fallbacks.server)
    for (const place of serverPlaces.slice(1)) {
      await model.go(place)
      const face = model.face()
      expect(face[place].fallback).toBe(fallbacks[place])
      expect(face[place].fallback).toMatch(/0\.2\.[34]/)
    }
  })

  test('Stop is asked first, naming how many are dropped, then runs the verb and reads back', async () => {
    const { model } = await opened('server')
    await model.go('activity')
    await model.go('server')
    model.ask('stop')
    const words = model.confirmWords('stop')
    expect(words.title).toBe('Stop the server?')
    expect(words.body).toMatch(/^\d+ (device or app|devices and apps) connected now (is|are) dropped\./)
    await model.confirmed()
    expect(model.confirm).toBeUndefined()
  })
})

describe('Devices and the pairing sheet (APP-10a)', () => {
  test('the paired devices, the admin mark, and the pending pairing', async () => {
    const face = (await opened('server:devices')).model.face().devices
    expect(face.rows.length).toBe(3)
    expect(face.rows.filter((row) => row.admin)).toHaveLength(1)
    expect(face.pending.length).toBe(1)
  })

  test('revoking a device is asked first, its apps named', async () => {
    const { model } = await opened('server:devices')
    const withApps = model.face().devices.rows.find((row) => row.apps.length > 0)!
    model.ask('revokeDevice', withApps.name)
    expect(model.confirmWords('revokeDevice').body).toContain(withApps.apps[0]!)
  })

  test('the pairing sheet shows the code, never the secret or the QR payload, and turns to Paired when the pending pairing is redeemed', async () => {
    const { model, clock } = await opened('server:pair')
    const face = model.face()
    expect(face.devices.pairSheet).toMatchObject({ step: 'waiting', code: 'K7M2Q-8XR4T', qr: true, expiry: 'Expires in 10:00' })
    expect(JSON.stringify(face)).not.toContain('5QW8JH2NMC7R3TYV6PBX9KDF4G')
    expect(JSON.stringify(face)).not.toContain('apogee_pair')
    clock.advance(5)
    await new Promise((resolve) => setTimeout(resolve, 50))
    expect(model.face().devices.pairSheet.step).toBe('paired')
    expect(model.face().devices.pairSheet.words).toMatch(/^Paired as /)
  })

  test('no code shows outside the pairing sheet', async () => {
    for (const route of ['server', 'server:devices', 'server:apps', 'server:activity', 'server:audit', 'server:people']) {
      const face = (await opened(route)).model.face()
      const { pairSheet: _pair, ...devices } = face.devices
      expect(JSON.stringify({ ...face, devices })).not.toContain('K7M2Q-8XR4T')
    }
  })
})

describe('Apps, Activity, Audit and People (APP-10a)', () => {
  test('an app asking for more says so; its scope sheet offers the grant', async () => {
    const { model } = await opened('server:scope')
    const face = model.face().apps
    expect(face.rows.find((row) => row.name === 'Notes Helper')!.asks).not.toBe('')
    expect(face.rows.find((row) => row.name === 'Recipe Reader')!.asks).toBe('')
    expect(face.scope?.app).toBe('Notes Helper')
    expect(face.scope?.grant).toBeDefined()
  })

  test('Activity and People carry the honesty line; billed use is marked', async () => {
    const activity = (await opened('server:activity')).model.face().activity
    expect(activity.honesty).toBe(honestyLine)
    expect(activity.rows.some((row) => row.use.some((use) => use.billed))).toBe(true)
    const people = (await opened('server:people')).model.face().people
    expect(people.honesty).toBe(honestyLine)
    expect(people.rows[0]!.owner).toBe(true)
    expect(people.rows.some((row) => row.billed)).toBe(true)
  })

  test('the audit list filters by who', async () => {
    const { model } = await opened('server:audit')
    const all = model.face().audit.rows.length
    model.setAuditWho('app')
    expect(model.face().audit.rows.length).toBeLessThan(all)
    expect(model.face().audit.who).toBe('app')
  })

  test('a member’s sheet: access, devices, and Cloud API use against a limit', async () => {
    const member = (await opened('server:member')).model.face().people.member
    expect(member?.name).toBe('Ada')
    expect(member?.cloud?.limit).toContain('$5.00')
  })
})

describe('the window’s words (APP-10a)', () => {
  test('the word "role" appears nowhere in the server module', () => {
    const root = join(__dirname, '../../../source/presentation/server')
    const files = readdirSync(root, { recursive: true, withFileTypes: true }).filter((entry) => entry.isFile())
    for (const file of files) expect(readFileSync(join(file.parentPath, file.name), 'utf8'), file.name).not.toMatch(/\brole\b(?!=)/i)
  })
})
