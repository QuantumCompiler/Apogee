import { ApogeeMenu } from '../Views/ApogeeMenu'
import { ServerWindow } from '../Views/ServerWindow'
import type { ServerWindowViewModel } from '../ViewModels/ServerWindowViewModel'
import { useServerPreview } from './ServerPreview'

/**
 * The Apogee Server window on its own (the Apple apps' APP-10a, drawn here
 * first), one export per state a person sees differently, each over the
 * stand-in's world and opened by the person's own acts.
 */
const frame = { width: 1080, height: 700, keys: false } as const

function Window({ route, then }: { readonly route: string; readonly then?: (model: ServerWindowViewModel) => void | Promise<void> }) {
  const { model, theme } = useServerPreview(route, then)
  return <ServerWindow model={model} theme={theme} frame={frame} />
}

/** Running as a background service, on the port it listens on. */
export const Running = () => <Window route="server" />

/** Stopped, the service not installed: Install and Start, and the stale record's problem. */
export const Stopped = () => <Window route="server:stopped" />

/** A change waiting for a restart: the record beside the config. */
export const Pending = () => <Window route="server:pending" />

/** An older apogee: each place's fallback, naming the release that brings it. */
export const Older = () => <Window route="server:older" />

/** The paired devices, the pending pairing, and the admin mark. */
export const Devices = () => <Window route="server:devices" />

/** The pairing sheet: the code, the QR's frame, where to connect, the pin, the expiry. */
export const Pair = () => <Window route="server:pair" />

/** The apps, each with its scope in plain words and what it asks beyond it. */
export const Apps = () => <Window route="server:apps" />

/** An app's scope sheet beside what it asked for. */
export const Scope = () => <Window route="server:scope" />

/** Who is connected, what runs, use per credential; metadata only. */
export const Activity = () => <Window route="server:activity" />

/** The audit log, newest first. */
export const Audit = () => <Window route="server:audit" />

/** The owner and the members. */
export const People = () => <Window route="server:people" />

/** A member's sheet: access, devices, apps and billed use against a limit. */
export const Member = () => <Window route="server:member" />

/** Revoking a device asked first, its apps named. */
export const RevokeAsked = () => <Window route="server:devices" then={(model) => model.ask('revokeDevice', 'Sam’s phone')} />

/** Stopping the server asked first, the count it drops named. */
export const StopAsked = () => <Window route="server" then={async (model) => { await model.go('activity'); await model.go('server'); model.ask('stop') }} />

function Menu() {
  const { model, theme } = useServerPreview('server')
  return (
    <div className="ap" data-theme={theme.theme} style={{ ...theme.style, position: 'relative', width: 620, height: 260, background: 'var(--surface-window)', color: 'var(--text-primary)', fontFamily: 'var(--font-ui)' }}>
      <ApogeeMenu model={model} />
    </div>
  )
}

/** The way in: the Apogee menu on a Mac that serves, and on one that doesn't. */
export const WayIn = () => <Menu />
