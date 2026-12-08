import { useEffect, useState } from 'react'
import agentsListBadConfig from '@recorded/business/reads/Fixtures/agents-list-bad-config.err?raw'
import { ReadRunner } from '../../../business/reads/ReadRunner'
import { Clock } from '../../../infrastructure/clock/Clock'
import { StandInChild } from '../../../infrastructure/process/StandInChild'
import { ThemeService } from '../../styles/Appearance/ThemeService'
import { ServerWindowViewModel } from '../ViewModels/ServerWindowViewModel'
import { serverRules, serverStarts } from './ServerWorlds'
import type { ServerStart } from './ServerWorlds'

/** The window a preview draws, its theme, and the clock its pairing waits on. */
export interface ServerPreview {
  readonly model: ServerWindowViewModel
  readonly theme: ThemeService
  readonly clock: Clock
}

/** Builds the server window over the stand-in answering `start`'s world, still, its reads not yet made. */
export function serverPreview(start: ServerStart): ServerPreview {
  const child = new StandInChild({ rules: serverRules(start.world), apogee: 'installed' }, { configTypoRefusal: agentsListBadConfig })
  const clock = new Clock({ start: 0, still: true })
  const model = new ServerWindowViewModel(new ReadRunner(child), clock)
  model.connect(child.locateBinary().case === 'found' ? StandInChild.binary : undefined)
  return { model, theme: new ThemeService(), clock }
}

/** Opens the window as `start` draws it, through the person's own acts: the window opened, the place gone to, its sheet opened. */
export async function setUpServer(model: ServerWindowViewModel, start: ServerStart): Promise<void> {
  await model.open()
  await model.go(start.place)
  if (start.sheet === 'pair') await model.openPair()
  if (start.sheet === 'scope') await model.openScope(start.subject ?? '')
  if (start.sheet === 'member') await model.openMember(start.subject ?? '')
}

/**
 * The server window for a preview (the Apple apps' APP-10a, drawn here
 * first), at one of its presets' starts: the stand-in, a still clock, the
 * window opened as the person opens it, then `then`. A place's preview may
 * not import `app`, so it names the mode rules' recording itself (1d).
 */
export function useServerPreview(route: string, then?: (model: ServerWindowViewModel) => void | Promise<void>): ServerPreview {
  const start = serverStarts[route] ?? serverStarts['server']!
  const [state] = useState(() => ({ preview: serverPreview(start), setUp: undefined as Promise<void> | undefined }))
  useEffect(() => {
    // Once, however often the effect runs (React's StrictMode runs it twice).
    state.setUp ??= (async () => {
      await setUpServer(state.preview.model, start)
      await then?.(state.preview.model)
    })()
  }, [state, start, then])
  return state.preview
}
