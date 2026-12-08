import { useEffect, useState } from 'react'
import agentsListBadConfig from '@recorded/business/reads/Fixtures/agents-list-bad-config.err?raw'
import { JobStarter } from '../../../business/jobs/SupervisedJob'
import type { JobStarting } from '../../../business/jobs/SupervisedJob'
import type { CommandRunning } from '../../../business/reads/CommandRunning'
import { ReadRunner } from '../../../business/reads/ReadRunner'
import { Clock } from '../../../infrastructure/clock/Clock'
import { StandInChild } from '../../../infrastructure/process/StandInChild'
import { ThemeService } from '../../styles/Appearance/ThemeService'
import { PaneGlanceViewModel, WebServerState } from '../ViewModels/PaneGlanceViewModel'
import { WebPageViewModel } from '../ViewModels/WebPageViewModel'
import { modRules, modStarts, openedGraph, searchQuestion, webStateText } from './ModWorlds'
import type { ModStart } from './ModWorlds'

/** The preset's "now": just after the recorded world was made, so its times read as today. */
export const modNow = '2026-12-08T06:05:00Z'

/** The page and the glance a preview draws, their theme, and the clock they tick on. */
export interface ModPreview {
  readonly page: WebPageViewModel
  readonly glance: PaneGlanceViewModel
  readonly theme: ThemeService
  readonly clock: Clock
  readonly child: StandInChild
}

/** Builds the page and the glance over the stand-in answering `start`'s world, still, nothing read yet. */
export function modPreview(start: ModStart): ModPreview {
  const child = new StandInChild({ rules: modRules(start.world), apogee: 'installed' }, { configTypoRefusal: agentsListBadConfig })
  const clock = new Clock({ start: 0, still: true, now: modNow })
  const { page, glance } = modViewModels(new ReadRunner(child), new JobStarter(child, clock), clock, start)
  page.connect(child.locateBinary().case === 'found' ? StandInChild.binary : undefined)
  return { page, glance, theme: new ThemeService(), clock, child }
}

/** The page and the glance over a runner and a job starter, as the app root builds them too. */
export function modViewModels(runner: CommandRunning, starter: JobStarting, clock: Clock, start: ModStart | undefined): { page: WebPageViewModel; glance: PaneGlanceViewModel } {
  const page = new WebPageViewModel(runner, starter, clock)
  const glance = new PaneGlanceViewModel(page, WebServerState.of(webStateText), clock, start?.glance === 'classic' || start?.glance === 'could-not-start' ? start.glance : 'running')
  return { page, glance }
}

/** Opens the page as `start` draws it, through the person's own acts; `afterTicks` runs once the start's ticks have played. */
export async function setUpMod(page: WebPageViewModel, start: ModStart): Promise<{ afterTicks?: () => Promise<void> }> {
  await page.readAll()
  switch (start.then) {
    case 'promote': {
      const run = page.face().training.recent.find((row) => row.promote !== undefined)
      run?.promote?.run()
      return {}
    }
    case 'rollback':
      page.face().ledger.ledgers.find((ledger) => ledger.rollBack !== undefined)?.rollBack?.run()
      return {}
    case 'rolled-back':
      page.face().ledger.ledgers.find((ledger) => ledger.rollBack !== undefined)?.rollBack?.run()
      await page.runConfirmed()
      return {}
    case 'graph':
      await page.openGraph(openedGraph)
      return {}
    case 'search':
      page.setQuery(searchQuestion)
      await page.search()
      return {}
    case 'read-again':
      // A minute on, Read again: the reads fail, the last good ones stay beside the CLI's sentence.
      return { afterTicks: () => page.readAgain() }
    default:
      return {}
  }
}

/**
 * The page or the glance for a preview, at one of its presets' starts: the
 * stand-in, a still clock, the page opened as the person opens it, its
 * ticks played, then `then`. A preview may not import `app`.
 */
export function useModPreview(route: string, then?: (preview: ModPreview) => void | Promise<void>): ModPreview {
  const start = modStarts[route] ?? modStarts['web']!
  const [state] = useState(() => ({ preview: modPreview(start), setUp: undefined as Promise<void> | undefined }))
  useEffect(() => {
    state.setUp ??= (async () => {
      const { afterTicks } = await setUpMod(state.preview.page, start)
      state.preview.clock.advance(start.ticks)
      await afterTicks?.()
      await then?.(state.preview)
    })()
  }, [state, start, then])
  return state.preview
}
