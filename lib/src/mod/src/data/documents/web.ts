// The browser UI server's state file, `web.json` (3a's `state.py`, shape
// `web-1`), read tolerantly: where it listens and with which launch token,
// the binary it drives, its Python, since when, its heartbeat, its tabs and
// jobs. A file of another shape is no state; a field missing is said. The
// mod reads it and never writes it (3a's server alone does).
import { decode } from './document'
import type { Decoded } from './document'

/** The shape the server writes. */
export const WEB_STATE_SHAPE = 'web-1'

/** The state file's fields as the mod uses them; the token stays here, never shown. */
export type WebStateFile = {
  port: number
  token: string
  pid?: number
  binary: { path: string; channel: string; version: string }
  python?: { path: string; version: string }
  startedAt: string
  heartbeatAt: string
  tabs: number
  jobs: number
  idleStopSeconds: number
}

/** The 30 minutes the server waits with no tab before it stops (3a's default), when the file says none. */
const IDLE_STOP_SECONDS = 1800

/** `web.json` read: its fields, or why it is no state the mod can use. */
export function decodeWebState(text: string): Decoded<WebStateFile> {
  const decoded = decode(text, top => {
    const shape = top.optionalText('shape')
    const port = top.number('port')
    const binary = top.optionalObject('binary', one => ({ path: one.text('path'), channel: one.text('channel'), version: one.text('version') }))
    if (binary === undefined) top.lack('binary')
    const python = top.optionalObject('python', one => ({ path: one.text('path'), version: one.text('version') }))
    const pid = top.optionalNumber('pid')

    return {
      shape,
      file: {
        port: port ?? 0,
        token: top.text('token'),
        ...(pid === undefined ? {} : { pid }),
        binary: binary ?? { path: '', channel: '', version: '' },
        ...(python === undefined ? {} : { python }),
        startedAt: top.text('started_at'),
        heartbeatAt: top.text('heartbeat_at'),
        tabs: top.optionalNumber('tabs') ?? 0,
        jobs: top.optionalNumber('jobs') ?? 0,
        idleStopSeconds: top.optionalNumber('idle_stop_seconds') ?? IDLE_STOP_SECONDS,
      },
    }
  })
  if (decoded.kind === 'unreadable') return decoded
  const { shape, file } = decoded.value
  if (shape !== WEB_STATE_SHAPE) {
    return { kind: 'unreadable', reason: shape === undefined ? 'it says no shape' : `its shape is ${shape}, not ${WEB_STATE_SHAPE}` }
  }
  if (file.port <= 0 || file.token === '') {
    return { kind: 'unreadable', reason: `it lacked ${decoded.missing.join(', ') || 'a port and token'}` }
  }

  return { kind: 'read', value: file, missing: decoded.missing }
}
