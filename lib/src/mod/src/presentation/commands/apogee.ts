// The `/apogee` slash command: registered at the session's start, answered
// over the binary discovery found. Presentation registers and words it;
// Business plans and runs (ADR 0001).
import type { EngineInterface } from 'claude-code'

import { sessionBinary } from '../../business/client/client'
import { planApogee, shownCommand } from '../../business/commands/plan'
import { runRead } from '../../business/commands/reads'
import { offeredTools } from '../../business/surfaces/surfaces'
import { launchWeb, noteWeb, stopWeb } from '../../business/web/web'
import type { DiscoveryOptions } from '../../infrastructure/discovery/discovery'
import type { WebOptions } from '../../infrastructure/web/options'
import { absenceText } from '../notices/absence'
import { launchSaid, launchText, stopText } from '../pane/glance'
import { openPane } from '../pane/open'
import { confirmAndRun } from './confirm'
import { binaryText, readText, toolsText, usageText } from './render'

/** Declares `/apogee` for the session. */
export async function registerApogee($: EngineInterface): Promise<void> {
  await $.command.register({
    name: 'apogee',
    description: "Apogee on this machine: the install check, the models, training's status, the graphs and knowledge records, the pane, Apogee's page in your browser; promote and rollback ask first",
    argumentHint: 'check | models | train status | graphs | knowledge <question> | promote <run> --as <backend> | rollback <backend> | pane | web [stop]',
  })
}

/** Answers `/apogee <args>`: the plan's read run and formatted, or its refusal said. */
export async function answerApogee($: EngineInterface, args: string, discovery: DiscoveryOptions, web: WebOptions): Promise<{ text: string }> {
  const plan = planApogee(args)
  if (plan.kind === 'pane') {
    // Opened whatever discovery found: the pane says an absence itself.
    return { text: await openPane($, web.pane) }
  }
  if (plan.kind === 'web' && plan.verb === 'stop') {
    // A stop needs no binary: the server named in the state file is ended, whichever it drives.
    const text = stopText(await stopWeb($, web.python))
    await noteWeb($, text)

    return { text }
  }
  const binary = await sessionBinary($)
  if (binary === undefined) {
    return { text: 'Apogee has not been looked for yet: the session has not started.' }
  }
  if (binary.kind === 'not-found') {
    return { text: absenceText(binary.skipped, discovery) }
  }
  if (plan.kind === 'overview') {
    return { text: `${binaryText(binary)}\n${toolsText(await offeredTools($))}\n\n${usageText()}` }
  }
  if (plan.kind === 'refused') {
    return { text: `${plan.reason}.\n\n${usageText()}` }
  }
  if (plan.kind === 'read') {
    return { text: readText(await runRead($, binary, plan), binary, shownCommand(binary.path, plan.args)) }
  }
  if (plan.kind === 'web') {
    const launch = await launchWeb($, binary, discovery, web.python)
    await noteWeb($, launchSaid(launch, binary))

    return { text: launchText(launch, binary) }
  }

  return { text: await confirmAndRun($, binary, plan.action, plan.args) }
}
