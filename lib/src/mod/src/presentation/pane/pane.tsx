// The pane's drawing (the render hook's answer for `{ component: 'Pane',
// requestId: 'apogee' }`), by the `pane` option (since 3d): the glance
// (glance.ts's face: the browser UI's state with Open, Copy link and Stop, or
// Start), or the detailed pane, the lines words.ts makes, each a Text with
// its buttons after it, from the elements the surface's table gives. Where
// the browser UI cannot run (Windows) the glance falls back to the detailed
// pane, saying why. A press runs here, in the mod: the glance's four, Read
// again, the promotion's pick, and promote and rollback, each only after its
// shown-command confirmation (confirm.ts).
import type { EngineInterface, RenderElement, RenderInput, RenderSurface } from 'claude-code'

import { sessionBinary } from '../../business/client/client'
import type { FoundBinary } from '../../business/client/client'
import { promotePlan, rollbackPlan } from '../../business/commands/plan'
import { dropPromotion, pickPromotion, readPane, shownPane } from '../../business/pane/pane'
import { channelFor, launchWeb, noteWeb, openWeb, shownWeb, stopWeb } from '../../business/web/web'
import type { DiscoveryOptions } from '../../infrastructure/discovery/discovery'
import type { WebOptions } from '../../infrastructure/web/options'
import { confirmAndRun } from '../commands/confirm'
import { absenceText } from '../notices/absence'
import { WEB_WORDS, glanceFace, isGlanceShown, launchSaid, openedText, stopText } from './glance'
import type { GlanceAct } from './glance'
import { NOT_LOOKED_TEXT, glanceText, paneLines } from './words'
import type { PaneAct } from './words'

/** Draws the pane: the absence, a widget's line, the glance, or every line of the detailed pane with its buttons. */
export async function drawPane($: EngineInterface, e: RenderInput<'Pane'>, discovery: DiscoveryOptions, web: WebOptions): Promise<RenderElement> {
  const { Box, Button, Markdown, Text } = $.ui.resolve(e)
  const binary = await sessionBinary($)
  if (binary === undefined) {
    return <Text>{NOT_LOOKED_TEXT}</Text>
  }
  if (binary.kind === 'not-found') {
    return <Text>{absenceText(binary.skipped, discovery)}</Text>
  }
  const shown = await shownPane($)
  if (e.props.placement === 'widget') {
    return <Text>{glanceText(shown)}</Text>
  }
  const webShown = await shownWeb($)
  if (isGlanceShown(web.pane, webShown)) {
    const face = glanceFace(binary, channelFor(binary, discovery), shown, webShown)

    return (
      <Box flexDirection="column">
        <Text bold>{face.line}</Text>
        <Text>{face.status}</Text>
        {face.tried.map(place => (
          <Box paddingLeft={2}>
            <Text>{`${place.path}: ${place.answered}`}</Text>
          </Box>
        ))}
        {face.facts.map(fact => (
          <Text>{`${fact.label}: ${fact.value}`}</Text>
        ))}
        {face.link === undefined ? null : <Markdown key="web:link" text={`[${face.link.text}](${face.link.href})`} />}
        {face.buttons.length === 0 ? null : (
          <Box flexDirection="row" gap={1}>
            {face.buttons.map(button => (
              <Button
                key={`web:${button.key}`}
                label={button.label}
                {...(button.isPrimary === true ? { variant: 'primary' as const } : {})}
                onPress={press => glanceAct($, binary, discovery, web, button.key, press.surface)}
              />
            ))}
          </Box>
        )}
        {face.said === undefined ? null : <Text dimColor>{face.said}</Text>}
        <Text dimColor>{face.setting}</Text>
      </Box>
    )
  }
  const lines = paneLines(binary, shown)
  if (web.pane === 'glance') lines.unshift({ text: WEB_WORDS.fallback, tone: 'dim' })

  return (
    <Box flexDirection="column">
      {lines.map(line => (
        <Box flexDirection="row" gap={1} marginTop={line.tone === 'heading' ? 1 : 0} paddingLeft={(line.indent ?? 0) * 2}>
          <Text bold={line.tone === 'heading' || line.tone === 'subheading'} dimColor={line.tone === 'dim'}>
            {line.text}
          </Text>
          {(line.buttons ?? []).map(button => (
            <Button key={button.key} label={button.label} onPress={() => act($, binary, button.act)} />
          ))}
        </Box>
      ))}
    </Box>
  )
}

/** What the pane draws when its drawing failed: that it did, and where to look. */
export function drawPaneFault($: EngineInterface, e: RenderInput<'Pane'>): RenderElement {
  const { Text } = $.ui.resolve(e)

  return <Text>Apogee's pane stopped before it drew; `claude --debug` says why.</Text>
}

/** Runs a press of the glance: its work goes on past the press; what became of it is kept for the glance to say. */
function glanceAct($: EngineInterface, binary: FoundBinary, discovery: DiscoveryOptions, web: WebOptions, what: GlanceAct, surface: RenderSurface): void {
  glancePressed($, binary, discovery, web, what, surface).catch(() => undefined)
}

async function glancePressed($: EngineInterface, binary: FoundBinary, discovery: DiscoveryOptions, web: WebOptions, what: GlanceAct, surface: RenderSurface): Promise<void> {
  if (what === 'open') return noteWeb($, openedText(await openWeb($)))
  if (what === 'stop') return noteWeb($, stopText(await stopWeb($, web.python)))
  if (what === 'start') return noteWeb($, launchSaid(await launchWeb($, binary, discovery, web.python), binary))
  const server = (await shownWeb($)).web.server
  if (server?.kind !== 'running') return noteWeb($, openedText({ kind: 'not-running' }))
  const copied = await $.ui.copy({ text: server.server.url, surface })

  return noteWeb($, copied.isCopied ? WEB_WORDS.copied : `The link could not be copied (${copied.reason}): Open it, or run /apogee web for the link.`)
}

/** Runs a press: its work goes on past the press, and an end that cannot be heard has nobody to tell. */
function act($: EngineInterface, binary: FoundBinary, what: PaneAct): void {
  pressed($, binary, what).catch(() => undefined)
}

async function pressed($: EngineInterface, binary: FoundBinary, what: PaneAct): Promise<void> {
  if (what.kind === 'reread') return readPane($, binary)
  if (what.kind === 'pick') return pickPromotion($, what.run)
  if (what.kind === 'unpick') return dropPromotion($)
  if (what.kind === 'promote') await dropPromotion($)
  const plan = what.kind === 'promote' ? promotePlan(what.run, what.backend) : rollbackPlan(what.backend)
  if (plan.kind !== 'action') {
    $.ui.toast(plan.kind === 'refused' ? `Not run: ${plan.reason}` : 'Not run.')

    return
  }
  // The pane is read back when the job ends (confirm.ts): the documents again, never a mirror of what the command said.
  $.ui.toast(await confirmAndRun($, binary, plan.action, plan.args))
}
