import type { ReactNode } from 'react'
import { useObserved } from '../../styles/Observation/useObserved'
import { ActivityPlace, AppsPlace, AuditPlace, DevicesPlace, PeoplePlace, ServerStatusPlace } from '../Views/ServerPlaces'
import { MemberSheet, PairSheet, ScopeSheet } from '../Views/ServerSheets'
import type { ServerWindowFace, ServerWindowViewModel } from '../ViewModels/ServerWindowViewModel'
import { useServerPreview } from './ServerPreview'

/**
 * The server window's places and sheets on their own (the Apple apps'
 * APP-10a, drawn here first), outside the window's chrome: each over its
 * preset's world, opened by the person's own acts.
 */
const frame = { width: 820, padding: '8px 0 24px', background: 'var(--surface-window)', color: 'var(--text-primary)', fontFamily: 'var(--font-ui)', fontSize: 'var(--t-body)', lineHeight: 1.5 } as const
const sheetFrame = { ...frame, width: 580, padding: '16px 20px', display: 'flex', flexDirection: 'column', gap: 12, fontSize: 'var(--t-small)' } as const

function Shown({ route, sheet = false, draw }: { readonly route: string; readonly sheet?: boolean; readonly draw: (face: ServerWindowFace, model: ServerWindowViewModel) => ReactNode }) {
  const { model, theme } = useServerPreview(route)
  useObserved(model)
  return (
    <div className="ap" data-theme={theme.theme} style={{ ...theme.style, ...(sheet ? sheetFrame : frame) }}>
      {draw(model.face(), model)}
    </div>
  )
}

/** The Server place, running. */
export const ServerAlone = () => <Shown route="server" draw={(face) => <ServerStatusPlace face={face.server} />} />

/** The Server place against an older apogee: its fallbacks. */
export const ServerOlder = () => <Shown route="server:older" draw={(face) => <ServerStatusPlace face={face.server} />} />

/** Devices on its own. */
export const DevicesAlone = () => <Shown route="server:devices" draw={(face) => <DevicesPlace face={face.devices} />} />

/** Apps on its own. */
export const AppsAlone = () => <Shown route="server:apps" draw={(face) => <AppsPlace face={face.apps} />} />

/** Activity on its own. */
export const ActivityAlone = () => <Shown route="server:activity" draw={(face) => <ActivityPlace face={face.activity} />} />

/** Audit on its own. */
export const AuditAlone = () => <Shown route="server:audit" draw={(face, model) => <AuditPlace face={face.audit} pick={(who) => model.setAuditWho(who)} />} />

/** People on its own. */
export const PeopleAlone = () => <Shown route="server:people" draw={(face) => <PeoplePlace face={face.people} />} />

/** The pairing sheet's content, waiting. */
export const PairAlone = () => <Shown route="server:pair" sheet draw={(face) => <PairSheet face={face.devices.pairSheet} />} />

/** An app's scope sheet's content. */
export const ScopeAlone = () => <Shown route="server:scope" sheet draw={(face) => (face.apps.scope ? <ScopeSheet face={face.apps.scope} /> : null)} />

/** A member's sheet's content. */
export const MemberAlone = () => <Shown route="server:member" sheet draw={(face) => (face.people.member ? <MemberSheet face={face.people.member} /> : null)} />
