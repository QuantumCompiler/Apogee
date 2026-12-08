import { useState } from 'react'
import { ConnectionIndicator } from '../ViewModels/ConnectionIndicator'
import { ConnectionBar, ConnectionMenu, OnThisMacOnly, UnreachableBanner } from '../Views/Connection'

/**
 * The window's connection on its own (the Apple apps' APP-7a): the toolbar
 * on This Mac, on a server, and on a server lost, its menu, the banner, and
 * the place-not-yet-remote state, each over one hand-built state.
 */
const frame = { position: 'relative', width: 960, height: 260, display: 'flex', flexDirection: 'column', background: 'var(--surface-window)', color: 'var(--text-primary)', fontFamily: 'var(--font-ui)' } as const

const servers = [{ id: 'server-1', name: 'studio.local' }]

function useIndicator(active: string | undefined, reachable = true): ConnectionIndicator {
  const [indicator] = useState(() => {
    const model = new ConnectionIndicator()
    model.show({ servers, active, reachable, appName: 'Apogee' })
    return model
  })
  return indicator
}

function Bar({ active, reachable = true, open = false }: { readonly active: string | undefined; readonly reachable?: boolean; readonly open?: boolean }) {
  const model = useIndicator(active, reachable)
  return (
    <div className="ap" data-theme="dark" style={frame}>
      <ConnectionBar model={model} menuOpen={open} toggleMenu={() => {}} />
      <UnreachableBanner model={model} />
    </div>
  )
}

/** On This Mac, a server paired: the laptop, the title unchanged. */
export const OnThisMac = () => <Bar active={undefined} />

/** On studio.local: the rack, the title naming it. */
export const OnServer = () => <Bar active="server-1" />

/** The menu open: This Mac, the server checked, New Window, Connections…. */
export const MenuOpen = () => <Bar active="server-1" open />

/** studio.local lost: the warning in the toolbar and the banner under it. */
export const ServerLost = () => <Bar active="server-1" reachable={false} />

/** The menu alone. */
export const Menu = () => {
  const model = useIndicator(undefined)
  return (
    <div className="ap" data-theme="dark" style={{ ...frame, height: 200 }}>
      <div style={{ position: 'relative', alignSelf: 'flex-end', width: 260 }}>
        <ConnectionMenu model={model} />
      </div>
    </div>
  )
}

/** Video while studio.local is in use: on this Mac only for now. */
export const VideoOnServer = () => {
  const model = useIndicator('server-1')
  const face = model.localOnly('video')
  return (
    <div className="ap" data-theme="dark" style={{ ...frame, height: 420 }}>
      {face ? <OnThisMacOnly face={face} useThisMac={() => {}} /> : null}
    </div>
  )
}
