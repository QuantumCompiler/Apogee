import knowledgeListFresh from '@recorded/business/reads/Fixtures/knowledge-list-fresh.err?raw'
import modelsListBadConfig from '@recorded/business/reads/Fixtures/models-list-bad-config.err?raw'
import attachLive from '../../../../fixtures/business/jobs/train-pipeline-attach-live-handmade.jsonl?raw'
import graphHtml from '../../../../fixtures/business/reads/graph-export-html-page-handmade.html?raw'
import graphList from '../../../../fixtures/business/reads/graph-list-handmade.json?raw'
import graphListNone from '../../../../fixtures/business/reads/graph-list-none.json?raw'
import graphListOlder from '../../../../fixtures/business/reads/graph-list-older-handmade.err?raw'
import graphReport from '../../../../fixtures/business/reads/graph-report-ingest-handmade.json?raw'
import graphStats from '../../../../fixtures/business/reads/graph-stats-ingest-handmade.json?raw'
import knowledgeEmpty from '../../../../fixtures/business/reads/knowledge-list-empty.json?raw'
import knowledgeSeven from '../../../../fixtures/business/reads/knowledge-list-seven-handmade.json?raw'
import knowledgeQuery from '../../../../fixtures/business/reads/knowledge-query-training-handmade.json?raw'
import modelsInfoGguf from '../../../../fixtures/business/reads/models-info-web-gguf-handmade.err?raw'
import modelsInfoSafetensors from '../../../../fixtures/business/reads/models-info-web-safetensors-handmade.json?raw'
import modelsInfoTuned from '../../../../fixtures/business/reads/models-info-web-tuned-handmade.json?raw'
import modelsInfoTunedGguf from '../../../../fixtures/business/reads/models-info-web-tuned-v2-gguf-handmade.json?raw'
import modelsListFresh from '../../../../fixtures/business/reads/models-list-fresh.json?raw'
import modelsListWeb from '../../../../fixtures/business/reads/models-list-web-handmade.json?raw'
import modelsStatusFresh from '../../../../fixtures/business/reads/models-status-fresh.json?raw'
import modelsStatusOlder from '../../../../fixtures/business/reads/models-status-older-handmade.json?raw'
import modelsStatusRoles from '../../../../fixtures/business/reads/models-status-roles.json?raw'
import attachOlder from '../../../../fixtures/business/reads/train-pipeline-attach-older-handmade.err?raw'
import trainPromote from '../../../../fixtures/business/reads/train-promote-handmade.txt?raw'
import trainRollback from '../../../../fixtures/business/reads/train-rollback-handmade.txt?raw'
import trainStatusFresh from '../../../../fixtures/business/reads/train-status-fresh.json?raw'
import trainStatusLive from '../../../../fixtures/business/reads/train-status-pipeline-live-handmade.json?raw'
import trainStatusWeb from '../../../../fixtures/business/reads/train-status-web-handmade.json?raw'
import versionsGguf from '../../../../fixtures/business/reads/train-versions-gguf-handmade.json?raw'
import versionsLedger from '../../../../fixtures/business/reads/train-versions-ledger-handmade.json?raw'
import versionsNone from '../../../../fixtures/business/reads/train-versions-none.json?raw'
import versionsPromoted from '../../../../fixtures/business/reads/train-versions-promoted-handmade.json?raw'
import versionsRolledBack from '../../../../fixtures/business/reads/train-versions-rolled-back-handmade.json?raw'
import versionDev from '../../../../fixtures/business/reads/version-dev-handmade.txt?raw'
import versionOlder from '../../../../fixtures/business/reads/version-older-handmade.txt?raw'
import webState from '../../../../fixtures/presentation/mod/web-state-handmade.json?raw'
import type { Answer, Rule, Rules } from '../../../infrastructure/process/StandInChild'

/**
 * The mod's worlds (design 2a): what the mod's server reads from the
 * binary, answered from the build tree's apogee 0.2.4 in a sandboxed home
 * (mock trainer and backends, its home rewritten to `/Users/someone`), the
 * fresh install captured by `npm run capture`, and the older binary as
 * apogee 0.2.1 answers -- `graph list` and `train pipeline attach` refused
 * with exit 106, `models status` with no `roles`, an empty knowledge store
 * exiting 1 with its sentence. Nothing here opens a port: the page's server
 * is drawn, never run.
 */
export type ModWorld = 'web' | 'fresh' | 'stale' | 'older' | 'older-live' | 'live' | 'ledger' | 'rolled-back'

const answer = (stdout: string): Answer => ({ stdout })
/** A read refused as an older binary refuses a word it lacks. */
const refused = (stderr: string): Answer => ({ stderr, exit: 106 })
/** The bad config's sentence, said by the verb that read it, as the CLI names its own verb. */
const badConfig = (verb: string): Answer => ({ stderr: modelsListBadConfig.replace(/^apogee [^:\s]+:/, `apogee ${verb}:`), exit: 1 })

/** The mod server's state file as the glance reads it (`web.json`, shape `web-1`), its token left out. */
export const webStateText = webState

/** The CLI's own exported graph page, as `graph export html --graph ingest -o -` printed it. */
export const graphPage = graphHtml

/** The graph the page opens, and the question its search asks. */
export const openedGraph = 'ingest'
export const searchQuestion = 'why did we cap training iterations'

/** The reads each world answers, in the page's order: version, roles, models, training, ledger, graphs, knowledge. */
function pageReads(world: ModWorld): Rule[] {
  const fresh = world === 'fresh'
  const older = world === 'older' || world === 'older-live'
  const stale = (good: string, verb: string): Rule['answer'] => [answer(good), badConfig(verb)]
  const ledger = (): Rule['answer'] => {
    if (fresh) return answer(versionsNone)
    if (world === 'ledger') return answer(versionsLedger)
    if (world === 'rolled-back') return [answer(versionsGguf), answer(versionsRolledBack)]
    if (world === 'stale') return stale(versionsGguf, 'train')
    return [answer(versionsGguf), answer(versionsPromoted)]
  }
  const training = (): Rule['answer'] => {
    if (fresh) return answer(trainStatusFresh)
    if (world === 'older-live') return answer(trainStatusLive)
    // Followed to its end: read again once its stream's document came.
    if (world === 'live') return [answer(trainStatusLive), answer(trainStatusWeb)]
    if (world === 'stale') return stale(trainStatusWeb, 'train')
    return answer(trainStatusWeb)
  }
  return [
    { arguments: ['models', 'status'], answer: fresh ? answer(modelsStatusFresh) : older ? answer(modelsStatusOlder) : world === 'stale' ? stale(modelsStatusRoles, 'models') : answer(modelsStatusRoles) },
    { arguments: ['models', 'list'], answer: fresh ? answer(modelsListFresh) : world === 'stale' ? stale(modelsListWeb, 'models') : answer(modelsListWeb) },
    { arguments: ['train', 'status'], answer: training() },
    { arguments: ['train', 'versions'], answer: ledger() },
    { arguments: ['graph', 'list'], answer: fresh ? answer(graphListNone) : older ? refused(graphListOlder) : world === 'stale' ? stale(graphList, 'graph') : answer(graphList) },
    { arguments: ['knowledge', 'list'], answer: fresh ? answer(knowledgeEmpty) : older ? { stderr: knowledgeListFresh, exit: 1 } : world === 'stale' ? stale(knowledgeSeven, 'knowledge') : answer(knowledgeSeven) },
    // What the app behind the page reads of each row it lists (the window's model facts), as the binary answered: the GGUF's handle is not a name `models info` takes.
    { arguments: ['models', 'info', 'tuned'], answer: answer(modelsInfoTuned) },
    { arguments: ['models', 'info', 'tiny/safetensors/aaaaaaaaaaaa'], answer: answer(modelsInfoSafetensors) },
    { arguments: ['models', 'info', 'tiny/gguf/ee07d8c41e2a'], answer: { stderr: modelsInfoGguf, exit: 1 } },
    { arguments: ['models', 'info', '/Users/someone/.apogee/models/tiny/gguf/30d9dde8bc9e/tuned-v2.gguf'], answer: answer(modelsInfoTunedGguf) },
    { arguments: ['graph', 'report'], answer: answer(graphReport) },
    { arguments: ['graph', 'stats'], answer: answer(graphStats) },
    { arguments: ['knowledge', 'query'], answer: answer(knowledgeQuery) },
  ]
}

/** The stand-in's rules for `world`: the page's reads, its text commands (`version`, the graph's page, promote and rollback) and the attach job. */
export function modRules(world: ModWorld): Required<Pick<Rules, 'reads' | 'commands' | 'jobs'>> {
  const older = world === 'older' || world === 'older-live'
  return {
    reads: pageReads(world),
    commands: [
      { arguments: ['version'], answer: answer(older ? versionOlder : versionDev) },
      { arguments: ['graph', 'export', 'html'], answer: answer(graphHtml) },
      { arguments: ['train', 'promote'], answer: answer(trainPromote) },
      { arguments: ['train', 'rollback'], answer: answer(trainRollback) },
    ],
    // `train pipeline attach`: 65c's stream, its `pipeline_attached` first; an older binary refuses the word.
    jobs: [{ arguments: ['train', 'pipeline', 'attach'], answer: older ? refused(attachOlder) : answer(attachLive) }],
  }
}

/** What a preset opens on the page, or the pane's glance. */
export interface ModStart {
  readonly world: ModWorld
  readonly surface: 'page' | 'glance'
  /** The page's: a dialog open, the graph opened, the search asked, or the act taken. */
  readonly then?: 'promote' | 'rollback' | 'rolled-back' | 'graph' | 'search' | 'read-again'
  /** The glance's: the server running, starting and not started, or the old pane behind its setting. */
  readonly glance?: 'running' | 'could-not-start' | 'classic'
  /** Ticks a still frame stands in. */
  readonly ticks: number
}

/** The fifteen `web…` and `pane…` presets, each with its world and what it opens. */
export const modStarts: Readonly<Record<string, ModStart>> = {
  web: { world: 'web', surface: 'page', ticks: 1 },
  'web:fresh': { world: 'fresh', surface: 'page', ticks: 1 },
  // A minute after the good read, Read again: every section's read fails with the CLI's sentence.
  'web:stale': { world: 'stale', surface: 'page', then: 'read-again', ticks: 150 },
  'web:older': { world: 'older', surface: 'page', ticks: 1 },
  // The pipeline followed from its stream: 30 lines in, the first stage's chart part drawn.
  'web:training-live': { world: 'live', surface: 'page', ticks: 30 },
  // An older binary refuses attach: train status read every 5 s, its stages, no chart.
  'web:training-elsewhere': { world: 'older-live', surface: 'page', ticks: 14 },
  'web:ledger': { world: 'ledger', surface: 'page', ticks: 1 },
  'web:confirm-promote': { world: 'web', surface: 'page', then: 'promote', ticks: 1 },
  'web:confirm-rollback': { world: 'web', surface: 'page', then: 'rollback', ticks: 1 },
  'web:rolled-back': { world: 'rolled-back', surface: 'page', then: 'rolled-back', ticks: 1 },
  'web:graph': { world: 'web', surface: 'page', then: 'graph', ticks: 1 },
  'web:knowledge-search': { world: 'web', surface: 'page', then: 'search', ticks: 1 },
  'pane:glance': { world: 'web', surface: 'glance', glance: 'running', ticks: 1 },
  'pane:glance-starting': { world: 'web', surface: 'glance', glance: 'could-not-start', ticks: 1 },
  'pane:classic': { world: 'web', surface: 'glance', glance: 'classic', ticks: 1 },
}

/** Whether `route` is one of the mod's presets. */
export function isModRoute(route: string): boolean {
  return modStarts[route] !== undefined
}
