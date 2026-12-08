import versionDev from '../../../fixtures/business/reads/harness-run-version-dev-handmade.json?raw'
import versionRelease from '../../../fixtures/business/reads/harness-run-version-release-handmade.json?raw'
import pairAnswer from '../../../fixtures/business/reads/pair-answer-handmade.json?raw'
import pairNoIdentity from '../../../fixtures/business/reads/pair-no-identity-handmade.json?raw'
import pairQr from '../../../fixtures/business/reads/pair-qr-handmade.json?raw'
import serveStart from '../../../fixtures/business/reads/serve-start-handmade.txt?raw'
import { describe, expect, test } from 'vitest'
import { HarnessRun, namesThisMachine, PairingAnswer, PairingCode, Pin, ServerError, ServerVersion } from '../../../source/business/reads/Connections'

describe("the connection's documents, in the CLI's shapes (APP-7a)", () => {
  test("POST /v1/pair's answer: the device's name and when it paired, the pin, the token said this once; any other body is none", () => {
    expect(PairingAnswer.of(pairAnswer)).toMatchObject({ name: 'laptop', kind: 'mac', pairedAt: '2026-12-07T18:42:10Z', pin: 'sha256//9ndc7uEkofq0oETc9vPC5bEqGudngHxu6uBEHnfb8oM=' })
    expect(PairingAnswer.of(pairAnswer)?.token).toMatch(/^apd_[0-9a-f]{64}$/)
    expect(PairingAnswer.of(pairNoIdentity)).toBeUndefined()
    expect(PairingAnswer.of('not json')).toBeUndefined()
  })

  test("a refusal is the server's own words: the 409's message", () => {
    expect(ServerError.message(pairNoIdentity)).toBe("this server has no TLS identity to bind a pairing to -- run 'apogee devices pair' on the server, which makes one")
    expect(ServerError.message(pairAnswer)).toBeUndefined()
  })

  test("apogee version, run over POST /v1/harness/run: the version and the channel, release or dev", () => {
    const release = HarnessRun.of(versionRelease)
    expect(release).toMatchObject({ exit: 0, stderrTail: '' })
    expect(ServerVersion.of(release?.stdout ?? '')).toEqual({ version: '0.2.4', channel: 'release' })
    expect(ServerVersion.of(HarnessRun.of(versionDev)?.stdout ?? '')).toEqual({ version: '0.2.4', channel: 'dev' })
    expect(ServerVersion.of('apogee 0.2.4 (1ddeb899)')).toBeUndefined()
    expect(HarnessRun.of(pairAnswer)).toBeUndefined()
  })

  test("a typed code's normal form: upper-cased, dashes and spaces dropped, O read as 0, I and L as 1", () => {
    expect(PairingCode.normal('k7m2q-8xr4t')).toBe('K7M2Q8XR4T')
    expect(PairingCode.normal('OIL 12-345')).toBe('01112345')
    expect(PairingCode.complete('K7M2Q-8XR4T')).toBe(true)
    expect(PairingCode.complete('K7M2Q')).toBe(false)
  })

  test("the QR code's payload: its addresses, port, pin and secret; anything else is none", () => {
    expect(PairingCode.offer(pairQr)).toEqual({ addresses: ['192.168.1.20', 'studio.local'], port: 8080, pin: 'sha256//9ndc7uEkofq0oETc9vPC5bEqGudngHxu6uBEHnfb8oM=', secret: 'q3vXc8Lr0Tz4Yp2Wb6Nm1Kd5Hs7Jf9Ga' })
    expect(PairingCode.offer('{"apogee_pair":2,"addresses":["a"],"port":1,"pin":"p","secret":"s"}')).toBeUndefined()
    expect(PairingCode.offer('a photo of a cat')).toBeUndefined()
  })

  test("the pin from the server's start line, and its first three groups of four to compare", () => {
    const pin = Pin.fromStartLines(serveStart)
    expect(pin).toBe('sha256//9ndc7uEkofq0oETc9vPC5bEqGudngHxu6uBEHnfb8oM=')
    expect(Pin.firstGroups(pin ?? '')).toBe('sha256//9ndc 7uEk ofq0 …')
  })

  test('an address naming this machine: loopback, or one of its own names; another machine is not', () => {
    for (const address of ['localhost', '127.0.0.1', '::1', '[::1]', 'Laptop.local', '192.168.1.14']) expect(namesThisMachine(address, ['laptop.local', '192.168.1.14'])).toBe(true)
    for (const address of ['studio.local', '192.168.1.20']) expect(namesThisMachine(address, ['laptop.local', '192.168.1.14'])).toBe(false)
  })
})
