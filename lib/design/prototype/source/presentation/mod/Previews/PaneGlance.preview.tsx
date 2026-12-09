import { ClassicPane, PaneGlance } from '../Views/PaneGlance'
import { useModPreview } from './ModPreview'

/** The mod's pane on its own (design 2a): the glance in its states, and the old pane behind its setting. */
const frame = { width: 1080, height: 560, keys: false } as const

function Pane({ route, starting }: { readonly route: string; readonly starting?: true }) {
  const { glance, theme } = useModPreview(route, starting ? ({ glance: model }) => model.start() : undefined)
  return <PaneGlance model={glance} theme={theme} frame={frame} />
}

/** Running: the line, the facts, Open, Copy link and Stop. */
export const Glance = () => <Pane route="pane:glance" />

/** Python not found: each place tried and what it answered. */
export const CouldNotStart = () => <Pane route="pane:glance-starting" />

/** Starting, after Start. */
export const Starting = () => <Pane route="pane:glance-starting" starting />

/** The old detailed pane behind the pane option. */
export const Classic = () => <Pane route="pane:classic" />

/** The old pane's lines on their own. */
export const ClassicLines = () => {
  const { page, theme } = useModPreview('web')
  return (
    <div className="ap" data-theme={theme.theme} style={{ ...theme.style, width: 'var(--layout-inspector)', background: 'var(--surface-sidebar)', color: 'var(--text-primary)', fontFamily: 'var(--font-ui)' }}>
      <ClassicPane page={page.face()} setting="The detailed pane, as it was." />
    </div>
  )
}
