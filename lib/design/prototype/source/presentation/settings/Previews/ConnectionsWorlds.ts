import versionDev from '../../../../fixtures/business/reads/harness-run-version-dev-handmade.json?raw'
import versionRelease from '../../../../fixtures/business/reads/harness-run-version-release-handmade.json?raw'
import pairAnswer from '../../../../fixtures/business/reads/pair-answer-handmade.json?raw'
import pairNoIdentity from '../../../../fixtures/business/reads/pair-no-identity-handmade.json?raw'
import pairQr from '../../../../fixtures/business/reads/pair-qr-handmade.json?raw'
import pairRefused from '../../../../fixtures/business/reads/pair-refused-handmade.json?raw'
import serveStart from '../../../../fixtures/business/reads/serve-start-handmade.txt?raw'
import { PairingAnswer, PairingCode, Pin } from '../../../business/reads/Connections'
import type { DeviceKeychain, PairedServer, ServerAnswering, ThisApp } from '../ViewModels/ConnectionsSettings'
import { ConnectionsSettings, MemoryKeychain } from '../ViewModels/ConnectionsSettings'

/**
 * The connection's world (the Apple apps' APP-7a, drawn here first): the
 * person's own `apogee serve` on another machine, answered from hand-made
 * documents in the CLI's shapes -- its start lines' pin, `POST /v1/pair`'s
 * answer and refusals, and `apogee version` run over `POST /v1/harness/run`
 * on a release or a dev server. Nothing here opens a socket. The proof's
 * HMAC is the Mac's to make: the stand-in takes the code by its normal form.
 */

/** The server: its certificate's name, its addresses and port, and the pin its start line prints. */
export const studio = { name: 'studio.local', addresses: ['studio.local', '192.168.1.20'], port: 8080, pin: Pin.fromStartLines(serveStart) ?? '' } as const

/** The code `apogee devices pair` printed for the presets, as a person types it. */
export const typedCode = 'K7M2Q-8XR4T'

/** This app: the release channel, the name it offers, and this Mac's own names. */
export const thisApp: ThisApp = { channel: 'release', deviceName: 'laptop', ownNames: ['laptop.local', '192.168.1.14'] }

/** The QR code's payload, as an image of it reads. */
export const qrPayload = pairQr

/** What the server is: a release one, a dev one, one with no TLS identity, or one gone. */
export type ServerWorld = 'release' | 'dev' | 'noIdentity' | 'gone'

/** The stand-in server of `world`. */
export function serverAnswering(world: ServerWorld = 'release'): ServerAnswering {
  const reach = (address: string, port: number) => world !== 'gone' && (studio.addresses as readonly string[]).includes(address) && port === studio.port
  const timedOut = { case: 'unreachable', reason: 'The request timed out' } as const
  const qrSecret = PairingCode.offer(pairQr)?.secret
  return {
    hello: async (address, port) => (reach(address, port) ? { case: 'answered', name: studio.name, pin: studio.pin } : timedOut),
    pair: async (address, port, pin, secret) => {
      if (!reach(address, port)) return timedOut
      if (world === 'noIdentity') return { status: 409, body: pairNoIdentity }
      const known = secret === PairingCode.normal(typedCode) || secret === qrSecret
      return known && pin === studio.pin ? { status: 200, body: pairAnswer } : { status: 401, body: pairRefused }
    },
    run: async (server, argv) => {
      if (!reach(server.address, server.port)) return timedOut
      if (argv.join(' ') === 'version') return { status: 200, body: world === 'dev' ? versionDev : versionRelease }
      return { status: 404, body: '{"error":{"message":"not found","type":"invalid_request_error"}}' }
    },
  }
}

/** studio.local, paired as `POST /v1/pair` answered it: what the presets start with. */
export function pairedStudio(): PairedServer {
  return { id: 'server-1', name: studio.name, address: '192.168.1.20', port: studio.port, channel: 'release', pairedAt: PairingAnswer.of(pairAnswer)?.pairedAt ?? '' }
}

/** Settings › Connections over the world, its QR image the recorded payload. */
export function connectionsIn(world: ServerWorld = 'release', keychain: DeviceKeychain = new MemoryKeychain(), app: ThisApp = thisApp): ConnectionsSettings {
  const connections = new ConnectionsSettings(serverAnswering(world), keychain, app)
  connections.readImage = async () => qrPayload
  return connections
}

/** How a connection preset leaves Settings › Connections, by its route. */
export type ConnectionsPreset = 'connections' | 'connections-empty' | 'pair-code' | 'pair-qr' | 'pair-confirm' | 'pair-wrong-channel' | 'pair-own-mac' | 'on-server' | 'server-unreachable'

/** The world each preset's server is. */
export function presetWorld(preset: ConnectionsPreset): ServerWorld {
  return preset === 'pair-wrong-channel' ? 'dev' : preset === 'server-unreachable' ? 'gone' : 'release'
}

/**
 * Sets `connections` up as `preset` draws it, through the person's own acts:
 * studio.local paired (and tested on the list), in use on a server preset
 * and lost on the unreachable one; a pair sheet filled by code or by QR
 * code, Connect pressed to step 2, or Pair pressed and refused.
 */
export async function setUpConnections(connections: ConnectionsSettings, preset: ConnectionsPreset): Promise<void> {
  const paired = preset === 'connections-empty' || preset.startsWith('pair-') ? [] : [pairedStudio()]
  connections.start(paired)
  switch (preset) {
    case 'connections':
      await connections.test('server-1')
      return
    case 'on-server':
      connections.use('server-1')
      return
    case 'server-unreachable':
      connections.use('server-1')
      connections.lost()
      return
    case 'pair-qr':
      connections.openPair()
      connections.setWay('qr')
      await connections.chooseImage()
      return
    case 'pair-code':
    case 'pair-confirm':
    case 'pair-wrong-channel':
    case 'pair-own-mac':
      connections.openPair()
      connections.typeCode(typedCode)
      connections.typeAddress(preset === 'pair-own-mac' ? 'laptop.local' : 'studio.local')
      if (preset === 'pair-code') return
      await connections.connect()
      if (preset === 'pair-wrong-channel') await connections.pair()
      return
    case 'connections-empty':
      return
  }
}

/** The connection presets by their routes: Settings › Connections' and the pair sheet's, and a place over a server. */
const presetRoutes: Readonly<Record<string, ConnectionsPreset>> = {
  'settings:connections': 'connections',
  'settings:connections-empty': 'connections-empty',
  'settings:pair-code': 'pair-code',
  'settings:pair-qr': 'pair-qr',
  'settings:pair-confirm': 'pair-confirm',
  'settings:pair-wrong-channel': 'pair-wrong-channel',
  'settings:pair-own-mac': 'pair-own-mac',
  'chat:on-server': 'on-server',
  'chat:server-unreachable': 'server-unreachable',
  'video:on-server': 'on-server',
}

/** The connection preset a route opens, if it is one. */
export function connectionsPresetOf(route: string): ConnectionsPreset | undefined {
  return presetRoutes[route]
}
