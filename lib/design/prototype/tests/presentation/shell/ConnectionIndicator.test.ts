import { describe, expect, test } from 'vitest'
import { ConnectionIndicator } from '../../../source/presentation/shell/ViewModels/ConnectionIndicator'

const studio = { id: 'server-1', name: 'studio.local' }
const attic = { id: 'server-2', name: 'attic.local' }

function on(active: string | undefined, reachable = true, appName = 'Apogee') {
  const indicator = new ConnectionIndicator()
  indicator.show({ servers: [studio, attic], active, reachable, appName })
  return indicator
}

describe('the connection indicator (APP-7a, drawn here first)', () => {
  test('with no server paired nothing is drawn: the window is exactly today’s', () => {
    const indicator = new ConnectionIndicator()
    expect(indicator.face()).toMatchObject({ shown: false, title: 'Apogee', banner: { shown: false } })
    expect(indicator.runsOn).toBe('')
    expect(indicator.localOnly('video')).toBeUndefined()
  })

  test('on This Mac: the laptop and its label, the title unchanged, no line in the session header', () => {
    const face = on(undefined).face()
    expect(face).toMatchObject({ shown: true, title: 'Apogee', indicator: { icon: 'laptop', label: 'This Mac', warning: false }, banner: { shown: false } })
    expect(on(undefined).localOnly('video')).toBeUndefined()
  })

  test('on a server: the rack and its name, the title naming it, the session header’s line; Apogee Dev on the dev channel', () => {
    const indicator = on('server-1')
    expect(indicator.face()).toMatchObject({ title: 'Apogee — studio.local', indicator: { icon: 'server', label: 'studio.local', warning: false } })
    expect(indicator.runsOn).toBe('on studio.local')
    expect(on('server-1', true, 'Apogee Dev').face().title).toBe('Apogee Dev — studio.local')
  })

  test('its menu: This Mac and each server, the one in use checked, a divider, New Window on each server, Connections…', () => {
    expect(on('server-1').face().menu).toEqual([
      { case: 'choice', label: 'This Mac', checked: false, server: 'this-mac' },
      { case: 'choice', label: 'studio.local', checked: true, server: 'server-1' },
      { case: 'choice', label: 'attic.local', checked: false, server: 'server-2' },
      { case: 'divider' },
      { case: 'newWindow', label: 'New Window on studio.local', server: 'server-1' },
      { case: 'newWindow', label: 'New Window on attic.local', server: 'server-2' },
      { case: 'connections', label: 'Connections…' },
    ])
  })

  test('a server lost: the warning and its label, the banner in the spec’s words, never a fallback', () => {
    const face = on('server-1', false).face()
    expect(face.indicator).toEqual({ icon: 'warning', label: 'studio.local — unreachable', warning: true })
    expect(face.banner).toEqual({ shown: true, title: 'studio.local is unreachable', text: 'The app never falls back to this Mac. A session in flight runs on at the server; Try again reattaches it.' })
    expect(face.title).toBe('Apogee — studio.local')
  })

  test('Video and Voice on a server: On this Mac only for now, naming the place and the server; every other place draws itself', () => {
    const indicator = on('server-1')
    expect(indicator.localOnly('video')).toEqual({
      title: 'On this Mac only for now',
      text: 'Video works with files on this Mac. While studio.local is in use, use it from This Mac (the indicator, or Settings › Connections).',
      button: 'Use This Mac',
    })
    expect(indicator.localOnly('voice')?.text).toMatch(/^Voice works with files on this Mac\./)
    expect(indicator.localOnly('sessions')).toBeUndefined()
    expect(indicator.localOnly('models')).toBeUndefined()
  })
})
