import { describe, expect, test } from 'vitest'
import { connectionsIn, pairedStudio, qrPayload, setUpConnections, thisApp, typedCode } from '../../../source/presentation/settings/Previews/ConnectionsWorlds'
import type { ServerWorld } from '../../../source/presentation/settings/Previews/ConnectionsWorlds'
import { MemoryKeychain, pairedOn } from '../../../source/presentation/settings/ViewModels/ConnectionsSettings'
import type { ConnectionsSettings } from '../../../source/presentation/settings/ViewModels/ConnectionsSettings'

/** Settings › Connections over a world, its doors recorded. */
function connections(world: ServerWorld = 'release', channel: 'release' | 'dev' = 'release') {
  const keychain = new MemoryKeychain()
  const model = connectionsIn(world, keychain, { ...thisApp, channel })
  const said: string[] = []
  const doors: string[] = []
  model.say = (text) => said.push(text)
  model.present = () => doors.push('present')
  model.dismissSheet = () => doors.push('dismiss')
  model.ask = () => doors.push('ask')
  return { model, keychain, said, doors }
}

/** The pair sheet filled by code, at `address`. */
function typed(model: ConnectionsSettings, address = 'studio.local') {
  model.openPair()
  model.typeCode(typedCode)
  model.typeAddress(address)
}

describe('Settings › Connections (APP-7a, drawn here first)', () => {
  test('with nothing paired: This Mac alone, in use, and the empty line; the window is handed no server', () => {
    const { model } = connections()
    const face = model.face()
    expect(face.lead).toBe('Where this app runs Apogee: the apogee on this Mac, over its pipes, or your own apogee serve on another machine, paired once.')
    expect(face.rows).toEqual([{ id: 'this-mac', name: 'This Mac', detail: 'The apogee on this Mac, over its pipes', inUse: true, isServer: false, test: { shown: false, ok: false, text: '' } }])
    expect(face.empty).toBe('No server paired. On the machine that serves, run apogee devices pair, then choose Pair… here.')
    expect(model.state()).toEqual({ servers: [], active: undefined, reachable: true, appName: 'Apogee' })
  })

  test('a paired server: its address, channel and date; Use moves the app to it; Test says what it reached', async () => {
    const { model } = connections()
    model.start([pairedStudio()])
    expect(model.face().rows[1]).toMatchObject({ id: 'server-1', name: 'studio.local', detail: '192.168.1.20:8080 · release channel · paired Dec 7, 2026', inUse: false, isServer: true })
    expect(model.face().empty).toBe('')
    await model.test('server-1')
    expect(model.face().rows[1]?.test).toEqual({ shown: true, ok: true, text: 'Reached studio.local: apogee 0.2.4, release channel' })
    model.use('server-1')
    expect(model.face().rows.map((row) => row.inUse)).toEqual([false, true])
    expect(model.state()).toMatchObject({ active: 'server-1', reachable: true, servers: [{ id: 'server-1', name: 'studio.local' }] })
  })

  test('Test on a server gone: the reason in its words', async () => {
    const { model } = connections('gone')
    model.start([pairedStudio()])
    await model.test('server-1')
    expect(model.face().rows[1]?.test).toEqual({ shown: true, ok: false, text: 'Could not reach studio.local: The request timed out' })
  })

  test('lost: the app says so and stays on the server; Try again on a server still gone says why in the toast', async () => {
    const { model, said } = connections('gone')
    model.start([pairedStudio()], 'server-1')
    model.lost()
    expect(model.state()).toMatchObject({ active: 'server-1', reachable: false })
    await model.tryAgain()
    expect(model.state()).toMatchObject({ active: 'server-1', reachable: false })
    expect(said).toEqual(['Could not reach studio.local: The request timed out'])
  })

  test('Try again on a server that answers again: reachable', async () => {
    const { model } = connections()
    model.start([pairedStudio()], 'server-1', false)
    await model.tryAgain()
    expect(model.state().reachable).toBe(true)
  })

  test('Forget… asks first, in the spec’s words; Forget deletes the Keychain item and the row, and This Mac is in use again', () => {
    const { model, keychain, doors } = connections()
    keychain.store('server-1', 'apd_x', 'sha256//x')
    model.start([pairedStudio()], 'server-1')
    model.askToForget('server-1')
    expect(doors).toEqual(['ask'])
    expect(model.confirmWords).toEqual({
      title: 'Forget studio.local?',
      body: "This Mac's token for studio.local is deleted from the Keychain. The server still lists this Mac until you run apogee devices revoke on it. To use it again, pair again.",
      confirm: 'Forget',
    })
    model.forget()
    expect(keychain.held.size).toBe(0)
    expect(model.face().rows).toHaveLength(1)
    expect(model.state().active).toBeUndefined()
  })

  test('New Window on a server: the toast says what opens and that this window keeps its own', () => {
    const { model, said } = connections()
    model.start([pairedStudio()])
    model.newWindow('server-1')
    expect(said).toEqual(['A new window opens on studio.local. This one stays on This Mac.'])
  })
})

describe('the pair sheet', () => {
  test('Pair… opens it on its code: the fields, the help, Connect off until a code and an address are given', () => {
    const { model, doors } = connections()
    model.openPair()
    expect(doors).toEqual(['present'])
    const sheet = model.face().sheet
    expect(sheet).toMatchObject({ shown: true, title: 'Pair with a server', step: 'enter', way: 'code', port: '8080', canConnect: false, help: 'On the server, run apogee devices pair. It prints the code, its addresses, the port and the pin.' })
    model.typeCode(typedCode)
    expect(model.face().sheet.canConnect).toBe(false)
    model.typeAddress('studio.local')
    expect(model.face().sheet.canConnect).toBe(true)
    model.typePort('http')
    expect(model.face().sheet.canConnect).toBe(false)
  })

  test('QR code: the image read, its first address and port taken, Connect on', async () => {
    const { model } = connections()
    model.openPair()
    model.setWay('qr')
    expect(model.face().sheet.canConnect).toBe(false)
    await model.chooseImage()
    expect(model.face().sheet).toMatchObject({ way: 'qr', read: 'Read the code: 192.168.1.20:8080', canConnect: true, refusal: '' })
  })

  test('an image with no pairing code in it: said in the sheet, Connect off', async () => {
    const { model } = connections()
    model.readImage = async () => 'a photo of a cat'
    model.openPair()
    model.setWay('qr')
    await model.chooseImage()
    expect(model.face().sheet).toMatchObject({ read: '', canConnect: false })
    expect(model.face().sheet.refusal).toMatch(/^That image holds no Apogee pairing code\./)
  })

  test('Connect: the server answered over TLS, nothing exchanged -- its name and the pin’s first three groups, to compare', async () => {
    const { model, keychain } = connections()
    typed(model)
    await model.connect()
    expect(model.face().sheet).toMatchObject({
      step: 'compare',
      server: 'Server: studio.local',
      pin: 'Pin: sha256//9ndc 7uEk ofq0 …',
      compare: "Compare the pin with the server's start line (apogee serve: TLS pin sha256//…). Pair only if they match.",
      canPair: true,
      refusal: '',
    })
    expect(keychain.held.size).toBe(0)
  })

  test('Pair: the token to the Keychain alone, the sheet closed, the toast, the new row not yet in use', async () => {
    const { model, keychain, said, doors } = connections()
    typed(model)
    await model.connect()
    await model.pair()
    expect(said).toEqual(['Paired with studio.local'])
    expect(doors).toEqual(['present', 'dismiss'])
    expect(model.face().sheet.shown).toBe(false)
    expect(model.face().rows[1]).toMatchObject({ name: 'studio.local', detail: 'studio.local:8080 · release channel · paired Dec 7, 2026', inUse: false })
    expect(model.state().active).toBeUndefined()
    expect([...keychain.held.entries()]).toEqual([['server-1', { token: expect.stringMatching(/^apd_/), pin: 'sha256//9ndc7uEkofq0oETc9vPC5bEqGudngHxu6uBEHnfb8oM=' }]])
    // The token is never in what the app keeps or draws.
    expect(JSON.stringify([model.servers, model.face(), model.state()])).not.toContain('apd_')
  })

  test('Pair by QR code: its secret stands in for the code', async () => {
    const { model, said } = connections()
    model.openPair()
    model.setWay('qr')
    await model.chooseImage()
    await model.connect()
    await model.pair()
    expect(said).toEqual(['Paired with studio.local'])
  })

  test('refused: this Mac itself, before anything is asked', async () => {
    const { model } = connections()
    for (const address of ['laptop.local', 'localhost', '127.0.0.1']) {
      typed(model, address)
      await model.connect()
      expect(model.face().sheet).toMatchObject({ shown: true, step: 'enter', refusal: 'That address is this Mac. A Mac with Apogee keeps its pipes: pair with your server on another machine.' })
    }
  })

  test('refused: an address that does not answer', async () => {
    const { model } = connections()
    typed(model, 'studio.lan')
    await model.connect()
    expect(model.face().sheet.refusal).toBe('Could not reach studio.lan:8080: The request timed out.')
  })

  test('refused: a code the server does not take (401)', async () => {
    const { model, keychain } = connections()
    model.openPair()
    model.typeCode('AAAAA-BBBBB')
    model.typeAddress('studio.local')
    await model.connect()
    await model.pair()
    expect(model.face().sheet).toMatchObject({ shown: true, refusal: 'The server refused the code: it may have expired, been used, or been mistyped. Run apogee devices pair again on the server.' })
    expect(keychain.held.size).toBe(0)
  })

  test("refused: a server with no TLS identity (409), in the server's words", async () => {
    const { model } = connections('noIdentity')
    typed(model)
    await model.connect()
    await model.pair()
    expect(model.face().sheet.refusal).toBe("this server has no TLS identity to bind a pairing to -- run 'apogee devices pair' on the server, which makes one")
  })

  test('refused: the release app and a dev server -- the token deleted, the revoke named with the device the server registered', async () => {
    const { model, keychain } = connections('dev')
    typed(model)
    await model.connect()
    await model.pair()
    expect(model.face().sheet.refusal).toBe('studio.local is on the dev channel. Apogee pairs only with a release server (apogee serve). On the server, run apogee devices revoke laptop to remove this Mac.')
    expect(keychain.held.size).toBe(0)
    expect(model.servers).toEqual([])
  })

  test('refused: a dev build and a release server, its twin', async () => {
    const { model } = connections('release', 'dev')
    expect(model.appName).toBe('Apogee Dev')
    typed(model)
    await model.connect()
    await model.pair()
    expect(model.face().sheet.refusal).toBe('studio.local is on the release channel. Apogee Dev pairs only with a dev server (apogee-dev serve). On the server, run apogee devices revoke laptop to remove this Mac.')
  })

  test('Cancel: the sheet closed, nothing kept', () => {
    const { model, doors } = connections()
    typed(model)
    model.cancelPair()
    expect(doors).toEqual(['present', 'dismiss'])
    expect(model.face().sheet).toMatchObject({ shown: false, code: '', address: '' })
  })
})

describe('the presets’ setup', () => {
  test('each preset through the person’s own acts', async () => {
    const at = async (preset: Parameters<typeof setUpConnections>[1], world: ServerWorld = 'release') => {
      const model = connectionsIn(world)
      await setUpConnections(model, preset)
      return model
    }
    expect((await at('connections')).face().rows[1]?.test.text).toBe('Reached studio.local: apogee 0.2.4, release channel')
    expect((await at('connections-empty')).face().empty).not.toBe('')
    expect((await at('pair-code')).face().sheet).toMatchObject({ shown: true, step: 'enter', canConnect: true })
    expect((await at('pair-qr')).face().sheet.read).toBe('Read the code: 192.168.1.20:8080')
    expect((await at('pair-confirm')).face().sheet.step).toBe('compare')
    expect((await at('pair-wrong-channel', 'dev')).face().sheet.refusal).toMatch(/^studio\.local is on the dev channel\./)
    expect((await at('pair-own-mac')).face().sheet.refusal).toMatch(/^That address is this Mac\./)
    expect((await at('on-server')).state()).toMatchObject({ active: 'server-1', reachable: true })
    expect((await at('server-unreachable', 'gone')).state()).toMatchObject({ active: 'server-1', reachable: false })
    expect(qrPayload).toContain('"apogee_pair":1')
  })

  test('a paired date as the list says it', () => {
    expect(pairedOn('2026-12-07T18:42:10Z')).toBe('Dec 7, 2026')
    expect(pairedOn('2026-01-31T00:00:00Z')).toBe('Jan 31, 2026')
  })
})
