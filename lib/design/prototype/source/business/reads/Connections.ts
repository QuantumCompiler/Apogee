import { JSONValue } from '../../data/protocol/JSONValue'
import { ReadDocument } from '../../data/protocol/ReadDocument'

/**
 * The documents the app's connection to a paired server reads (the Apple
 * apps' APP-7a, drawn here first): the CLI's 59a pairing and 59d harness run,
 * in the shapes `reference/cli/http-api.md` gives them. The Mac keeps these
 * in `DataConnections` (`PairingCode`, `PairedServer`) and
 * `BusinessConnections`; the design reads them beside its other documents.
 */

/** The install channel a binary was built for, as `apogee version` prints it. */
export type Channel = 'release' | 'dev' | 'test'

/**
 * `POST /v1/pair`'s `200`: the device's record, its token said this once,
 * and the pin the server bound the pairing to. The token goes to the
 * Keychain and nowhere else; nothing here keeps it.
 */
export interface PairingAnswer {
  /** The device's name as the server registered it: what `apogee devices revoke` takes. */
  readonly name: string
  readonly kind: string
  readonly pairedAt: string
  readonly pin: string
  readonly token: string
}

export const PairingAnswer = {
  /** The answer `text` holds (`"object":"device.pairing"`), or `undefined` for any other body. */
  of(text: string): PairingAnswer | undefined {
    const document = ReadDocument.from(text)
    if (document?.object !== 'device.pairing') return undefined
    const value = document.value
    const field = (key: string) => JSONValue.string(value[key])
    const token = field('token')
    const pin = field('pin')
    if (token === undefined || pin === undefined) return undefined
    return { name: field('name') ?? 'device', kind: field('kind') ?? '', pairedAt: field('paired_at') ?? '', pin, token }
  },
}

/** The server's own words for a refusal: `{"error":{"message":…}}`, every plane's error body. */
export const ServerError = {
  message(text: string): string | undefined {
    const document = ReadDocument.from(text)
    return document ? JSONValue.string(JSONValue.object(document.value.error)?.message) : undefined
  },
}

/** `POST /v1/harness/run`'s answer (`"object":"harness.run"`): a short command's exit and stdout. */
export interface HarnessRun {
  readonly exit: number
  readonly stdout: string
  readonly stderrTail: string
}

export const HarnessRun = {
  of(text: string): HarnessRun | undefined {
    const document = ReadDocument.from(text)
    if (document?.object !== 'harness.run') return undefined
    const value = document.value
    return { exit: JSONValue.int(value.exit) ?? 1, stdout: JSONValue.string(value.stdout) ?? '', stderrTail: JSONValue.string(value.stderr_tail) ?? '' }
  },
}

/** `apogee version`'s text: its first line (`apogee 0.2.4 (…)`) and its `channel:` line. */
export interface ServerVersion {
  /** The version alone: `0.2.4`. */
  readonly version: string
  readonly channel: string
}

export const ServerVersion = {
  of(text: string): ServerVersion | undefined {
    const lines = text.split('\n')
    const first = /^\S+ (\S+)/.exec(lines[0] ?? '')
    const channel = lines.map((line) => /^channel: (\S+)$/.exec(line)?.[1]).find((found) => found !== undefined)
    if (!first?.[1] || channel === undefined) return undefined
    return { version: first[1], channel }
  },
}

/** The QR code's payload, `{"apogee_pair":1,"addresses":[…],"port":N,"pin":"sha256//…","secret":"…"}`: its secret stands in for the code. */
export interface PairingOffer {
  readonly addresses: readonly string[]
  readonly port: number
  readonly pin: string
  readonly secret: string
}

export const PairingCode = {
  /** A typed code's normal form, the one its verifier is made from: upper-cased, dashes and spaces dropped, `O` read as `0` and `I`/`L` as `1`. */
  normal(code: string): string {
    return code.toUpperCase().replace(/[-\s]/g, '').replace(/O/g, '0').replace(/[IL]/g, '1')
  },

  /** Whether a typed code has the code's length once normal: ten characters (`XXXXX-XXXXX`). */
  complete(code: string): boolean {
    return PairingCode.normal(code).length === 10
  },

  /** The QR code's payload `text` holds, or `undefined` for anything else. */
  offer(text: string): PairingOffer | undefined {
    const value = JSONValue.object(JSONValue.parse(text))
    if (!value || JSONValue.int(value.apogee_pair) !== 1) return undefined
    const addresses = (JSONValue.array(value.addresses) ?? []).flatMap((entry) => {
      const address = JSONValue.string(entry)
      return address === undefined ? [] : [address]
    })
    const port = JSONValue.int(value.port)
    const pin = JSONValue.string(value.pin)
    const secret = JSONValue.string(value.secret)
    if (addresses.length === 0 || port === undefined || pin === undefined || secret === undefined) return undefined
    return { addresses, port, pin, secret }
  },
}

export const Pin = {
  /** The pin as the server's start line prints it, `apogee serve: TLS pin sha256//… -- …`. */
  fromStartLines(text: string): string | undefined {
    return /TLS pin (sha256\/\/\S+)/.exec(text)?.[1]
  },

  /** The pin's first groups of four, for the person to compare with the start line: `sha256//9ndc 7uEk ofq0 …`. */
  firstGroups(pin: string, count = 3): string {
    const body = pin.replace(/^sha256\/\//, '')
    const groups = Array.from({ length: count }, (_, index) => body.slice(index * 4, index * 4 + 4)).filter((group) => group !== '')
    return `sha256//${groups.join(' ')} …`
  },
}

/** Whether `address` names this machine itself: loopback, or one of this Mac's own names (handed in). A Mac with Apogee keeps its pipes. */
export function namesThisMachine(address: string, ownNames: readonly string[]): boolean {
  const host = address.trim().toLowerCase().replace(/^\[|\]$/g, '')
  if (host === 'localhost' || host === '::1' || host === '0.0.0.0' || /^127\./.test(host)) return true
  return ownNames.some((name) => name.toLowerCase() === host)
}
