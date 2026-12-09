// The browser UI as the session knows it (since 3d): the platform, the
// Python found (or every place tried), the server's state file as last
// read, whether a start is under way, and the last thing said of a start,
// stop, Open or Copy link. One $.state value, declared in the contract
// (types/index.d.ts): the pane's render hook reads it, so each write draws
// the glance again.
import { atom, read, update } from 'claude-code'
import type { EngineInterface } from 'claude-code'

import type { ApogeePlatform, ApogeePython, ApogeeWebState } from '../../../types'

// Change the tag when the value's fields change.
const WEB = atom({ plugin: 'apogee', key: 'web' } as const, {}, { shape: 'web-1' })

/** Keeps the platform the engine said. */
export async function recordPlatform($: EngineInterface, platform: ApogeePlatform): Promise<void> {
  await update($, WEB, state => ({ ...state, platform }))
}

/** Keeps the ladder's answer. */
export async function recordPython($: EngineInterface, python: ApogeePython): Promise<void> {
  await update($, WEB, state => ({ ...state, python }))
}

/** Keeps the state file as read at `at`. */
export async function recordServer($: EngineInterface, server: NonNullable<ApogeeWebState['server']>, at: number): Promise<void> {
  await update($, WEB, state => ({ ...state, server, readAt: at }))
}

/** Marks a start under way, or over. */
export async function recordStarting($: EngineInterface, isStarting: boolean): Promise<void> {
  await update($, WEB, state => {
    const { isStarting: _, ...rest } = state

    return isStarting ? { ...rest, isStarting: true as const } : rest
  })
}

/** Keeps what was last said of the browser UI, or none. */
export async function recordSaid($: EngineInterface, said: string | undefined): Promise<void> {
  await update($, WEB, state => {
    const { said: _, ...rest } = state

    return said === undefined ? rest : { ...rest, said }
  })
}

/** The browser UI's state as last kept. */
export async function readWebState($: EngineInterface): Promise<ApogeeWebState> {
  return read($, WEB)
}
