import { describe, expect, test } from 'vitest'
import { modPreview, setUpMod } from '../../../source/presentation/mod/Previews/ModPreview'
import { modStarts, webStateText } from '../../../source/presentation/mod/Previews/ModWorlds'
import { glanceWords, pythonLadder } from '../../../source/presentation/mod/ViewModels/PaneGlanceViewModel'

async function glance(route: string) {
  const start = modStarts[route]!
  const preview = modPreview(start)
  await setUpMod(preview.page, start)
  return preview.glance
}

describe('the pane’s glance (design 2a)', () => {
  test('running: the widget’s line, the facts, Open, Copy link and Stop, the link’s token elided', async () => {
    const model = await glance('pane:glance')
    const face = model.face()
    expect(face.line).toBe('Apogee: nothing running · tuned v2')
    expect(face.acts.map((act) => act.label)).toEqual(['Open', 'Copy link', 'Stop'])
    expect(face.link).toBe('http://127.0.0.1:52817/open?token=…')
    expect(face.facts.find((fact) => fact.label === 'Drives')?.value).toBe('/Users/someone/.local/bin/apogee-dev · apogee 0.2.4 · dev channel')
    face.acts[1]!.run()
    expect(model.face().said).toBe(glanceWords.copied)
    model.face().acts[2]!.run()
    expect(model.face().acts.map((act) => act.label)).toEqual(['Start'])
  })

  test('could not start: each place tried and what it answered, and Start', async () => {
    const face = (await glance('pane:glance-starting')).face()
    expect(face.status).toBe(glanceWords.couldNotStart)
    expect(face.tried).toEqual(pythonLadder)
    expect(face.link).toBeUndefined()
  })

  test('the old pane behind its setting', async () => {
    expect((await glance('pane:classic')).face().classic).toBe(true)
  })

  test('the state fixture holds no token', () => {
    expect(webStateText).not.toMatch(/token/)
  })
})
