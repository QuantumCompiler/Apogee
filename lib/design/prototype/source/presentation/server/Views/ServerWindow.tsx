import { useEffect } from 'react'
import type { CSSProperties, ReactNode } from 'react'
import { ConfirmHost, SheetHost } from '../../shell/Views/Hosts'
import type { ThemeService } from '../../styles/Appearance/ThemeService'
import { Icon } from '../../styles/Components/Icon'
import type { IconName } from '../../styles/Icons/IconNames'
import { useObserved } from '../../styles/Observation/useObserved'
import { serverPlaceFor } from '../ViewModels/ServerKeys'
import type { ServerPlace } from '../ViewModels/ServerKeys'
import type { ServerWindowViewModel } from '../ViewModels/ServerWindowViewModel'
import { ActivityPlace, AppsPlace, AuditPlace, DevicesPlace, PeoplePlace, ServerStatusPlace } from './ServerPlaces'
import { MemberSheet, PairSheet, ScopeSheet } from './ServerSheets'

/** Each place's icon, from `styles`' set: no glyph is added for the window. */
const icons: Readonly<Record<ServerPlace, IconName>> = {
  server: 'server',
  devices: 'laptop',
  apps: 'desktop',
  activity: 'monitor',
  audit: 'document',
  people: 'private',
}

/** A gallery frame the window is drawn in, as the shell's: its size and whether it takes the page's keys. */
export interface ServerFrame {
  readonly width: number
  readonly height: number
  readonly keys: boolean
}

/**
 * The Apogee Server window (the Apple apps' APP-10a, drawn here first): a
 * second window beside the harness window, never inside its sidebar --
 * its own chrome titled "Apogee Server", its own sidebar of six places
 * with their keys (⌘1–⌘6, taken only while it is focused), the place
 * shown, and its own sheet and confirm hosts. The theme is the app's.
 */
export function ServerWindow({ model, theme, frame }: { readonly model: ServerWindowViewModel; readonly theme: ThemeService; readonly frame?: ServerFrame | undefined }) {
  useObserved(model)
  useObserved(theme)
  const keys = frame?.keys ?? true
  useEffect(() => {
    if (!keys) return
    const onKey = (event: KeyboardEvent) => {
      const place = serverPlaceFor(event)
      if (place === undefined) return
      event.preventDefault()
      void model.go(place)
    }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [model, keys])
  const face = model.face()
  const style = {
    ...theme.style,
    height: frame ? frame.height : '100vh',
    minHeight: 'var(--layout-window-min-height)',
    display: 'flex',
    position: 'relative',
    overflow: 'hidden',
    background: 'var(--surface-window)',
    color: 'var(--text-primary)',
    fontFamily: 'var(--font-ui)',
    fontSize: 'var(--t-body)',
    lineHeight: 1.5,
    WebkitFontSmoothing: 'antialiased',
  } as CSSProperties
  const confirm = model.confirm === undefined ? undefined : model.confirmWords(model.confirm)
  return (
    <div className="ap" data-theme={theme.theme} data-window="server" style={style}>
      <aside aria-label="Apogee Server" style={{ flex: '0 0 var(--layout-sidebar)', display: 'flex', flexDirection: 'column', background: 'var(--surface-sidebar)', borderRight: '1px solid var(--line-border)' }}>
        <div style={{ flex: '0 0 var(--layout-header)', display: 'flex', alignItems: 'center', gap: 8, padding: '0 10px 0 18px' }}>
          <span aria-hidden="true" style={{ display: 'flex', gap: 8 }}>
            {['close', 'minimize', 'zoom'].map((light) => (
              <span key={light} style={{ width: 12, height: 12, borderRadius: 'var(--radius-dot)', background: `var(--window-${light})` }} />
            ))}
          </span>
        </div>
        <div style={{ padding: '0 18px 12px' }}>
          <div style={{ fontSize: 'var(--t-h3)', fontWeight: 600 }}>{face.title}</div>
          <div style={{ fontSize: 'var(--t-small)', color: 'var(--text-secondary)', overflowWrap: 'anywhere' }}>{face.subtitle}</div>
        </div>
        <nav aria-label="Server places" style={{ display: 'flex', flexDirection: 'column', gap: 2, padding: '0 8px' }}>
          {face.places.map((place) => (
            <button
              key={place.place}
              type="button"
              className="hv"
              onClick={() => void model.go(place.place)}
              aria-current={place.current ? 'page' : undefined}
              style={{ display: 'flex', alignItems: 'center', gap: 10, height: 30, padding: '0 10px', border: 0, borderRadius: 'var(--radius-row)', background: place.current ? 'var(--surface-selection)' : 'transparent', color: place.current ? 'var(--text-primary)' : 'var(--text-secondary)', fontSize: 'var(--t-dense)', textAlign: 'left' }}
            >
              <Icon name={icons[place.place]} size={15} />
              <span style={{ flex: '1 1 auto' }}>{place.title}</span>
              <span className="mono" style={{ fontSize: 'var(--t-meta)', color: 'var(--text-tertiary)' }}>
                {place.keys}
              </span>
            </button>
          ))}
        </nav>
      </aside>
      <div data-place={`server:${face.place}`} style={{ flex: '1 1 0', minWidth: 0, display: 'flex', flexDirection: 'column', overflowY: 'auto' }}>
        <PlaceBody model={model} />
        {face.said !== '' ? (
          <p role="status" style={{ margin: '0 28px 18px', fontSize: 'var(--t-small)', color: 'var(--text-secondary)', overflowWrap: 'anywhere' }}>
            {face.said}
          </p>
        ) : null}
      </div>
      {model.sheet === 'pair' ? (
        <SheetHost title="Pair a device" subtitle="The code shows here, at this Mac, and nowhere else." width={580} right={[{ label: face.devices.pairSheet.step === 'paired' ? 'Done' : 'Cancel', kind: face.devices.pairSheet.step === 'paired' ? 'btn-p' : 'btn-g', run: () => model.closeSheet() }]}>
          <PairSheet face={face.devices.pairSheet} />
        </SheetHost>
      ) : null}
      {model.sheet === 'scope' && face.apps.scope ? (
        <SheetHost
          title={face.apps.scope.app}
          subtitle={face.apps.scope.subtitle}
          width={580}
          right={[{ label: 'Close', run: () => model.closeSheet() }, ...(face.apps.scope.grant ? [{ label: 'Grant what it asked for', kind: 'btn-p' as const, run: face.apps.scope.grant }] : [])]}
        >
          <ScopeSheet face={face.apps.scope} />
        </SheetHost>
      ) : null}
      {model.sheet === 'member' && face.people.member ? (
        <SheetHost title={face.people.member.name} subtitle={face.people.member.subtitle} width={580} right={[{ label: 'Close', run: () => model.closeSheet() }]}>
          <MemberSheet face={face.people.member} />
        </SheetHost>
      ) : null}
      {confirm ? (
        <ConfirmHost title={confirm.title} body={confirm.body} cancel={{ label: 'Cancel', run: () => model.dismissConfirm() }} confirm={{ label: confirm.confirm, run: () => void model.confirmed(), ...(confirm.destructive ? { destructive: true } : {}) }} />
      ) : null}
    </div>
  )
}

/** The place shown, under its own header. */
function PlaceBody({ model }: { readonly model: ServerWindowViewModel }): ReactNode {
  const face = model.face()
  switch (face.place) {
    case 'server':
      return <ServerStatusPlace face={face.server} />
    case 'devices':
      return <DevicesPlace face={face.devices} />
    case 'apps':
      return <AppsPlace face={face.apps} />
    case 'activity':
      return <ActivityPlace face={face.activity} />
    case 'audit':
      return <AuditPlace face={face.audit} pick={(who) => model.setAuditWho(who)} />
    case 'people':
      return <PeoplePlace face={face.people} />
  }
}
