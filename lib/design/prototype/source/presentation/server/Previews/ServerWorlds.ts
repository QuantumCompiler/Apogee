import appsList from '../../../../fixtures/business/reads/apps-list-handmade.json?raw'
import auditList from '../../../../fixtures/business/reads/audit-list-handmade.json?raw'
import configServe from '../../../../fixtures/business/reads/config-get-serve-handmade.json?raw'
import configServePending from '../../../../fixtures/business/reads/config-get-serve-pending-handmade.json?raw'
import devicesList from '../../../../fixtures/business/reads/devices-list-handmade.json?raw'
import devicesPaired from '../../../../fixtures/business/reads/devices-list-paired-handmade.json?raw'
import devicesPair from '../../../../fixtures/business/reads/devices-pair-handmade.json?raw'
import peopleList from '../../../../fixtures/business/reads/people-list-handmade.json?raw'
import serveActivity from '../../../../fixtures/business/reads/serve-activity-handmade.json?raw'
import serveReload from '../../../../fixtures/business/reads/serve-reload-handmade.json?raw'
import serviceAbsent from '../../../../fixtures/business/reads/serve-service-absent-handmade.json?raw'
import serviceInstalled from '../../../../fixtures/business/reads/serve-service-installed-handmade.json?raw'
import statusPending from '../../../../fixtures/business/reads/serve-status-pending-handmade.json?raw'
import statusRunning from '../../../../fixtures/business/reads/serve-status-running-handmade.json?raw'
import statusStopped from '../../../../fixtures/business/reads/serve-status-stopped-handmade.json?raw'
import olderRefusal from '../../../../fixtures/business/reads/server-older-refusal-handmade.err?raw'
import usage from '../../../../fixtures/business/reads/usage-handmade.json?raw'
import type { Answer, Rule, Rules } from '../../../infrastructure/process/StandInChild'

/**
 * The server window's worlds (the Apple apps' APP-10a, drawn here first):
 * this Mac's server as the CLI's tracks 62 and 63 report it, answered from
 * hand-made documents in the shapes the build tree's apogee 0.2.4 printed in
 * a sandboxed probe -- running as a background service, stopped with the
 * service not installed, a change waiting for a restart, and an older
 * apogee that refuses every word the window reads (exit 109, the CLI's own
 * "not expected"). Nothing here opens a socket or runs launchctl.
 */
export type ServerWorld = 'running' | 'stopped' | 'pending' | 'older'

const answer = (stdout: string): Answer => ({ stdout })
const older: Answer = { stderr: olderRefusal, exit: 109 }

/** The reads every world but the older one answers the same. */
function placeReads(): Rule[] {
  return [
    // devices list: the paired three and the pending pairing, then -- the next look while the pairing sheet waits -- that pairing redeemed.
    { arguments: ['devices', 'list'], answer: [answer(devicesList), answer(devicesPaired)] },
    { arguments: ['devices', 'pair'], answer: answer(devicesPair) },
    { arguments: ['apps', 'list'], answer: answer(appsList) },
    { arguments: ['serve', 'activity'], answer: answer(serveActivity) },
    { arguments: ['usage'], answer: answer(usage) },
    { arguments: ['audit', 'list'], answer: answer(auditList) },
    { arguments: ['people', 'list'], answer: answer(peopleList) },
  ]
}

/** The verbs the window's changes run, each answered done, as the read-back then shows what changed. */
function changes(): Rule[] {
  const done = answer('')
  return [
    { arguments: ['serve', 'reload'], answer: answer(serveReload) },
    ...['install', 'start', 'stop', 'restart', 'uninstall'].map((verb): Rule => ({ arguments: ['serve', 'service', verb], answer: answer(serviceInstalled) })),
    { arguments: ['devices', 'revoke'], answer: done },
    { arguments: ['devices', 'admin'], answer: done },
    { arguments: ['apps', 'scope'], answer: done },
    { arguments: ['apps', 'revoke'], answer: done },
    { arguments: ['people', 'remove'], answer: done },
  ]
}

/** The stand-in's rules for `world`. */
export function serverRules(world: ServerWorld): Required<Pick<Rules, 'reads' | 'commands'>> {
  if (world === 'older') {
    const words = [['serve', 'status'], ['serve', 'service', 'status'], ['config', 'get', 'serve'], ['devices', 'list'], ['devices', 'pair'], ['apps', 'list'], ['serve', 'activity'], ['usage'], ['audit', 'list'], ['people', 'list']]
    return { reads: words.map((args): Rule => ({ arguments: args, answer: older })), commands: [] }
  }
  const status = world === 'stopped' ? statusStopped : world === 'pending' ? statusPending : statusRunning
  return {
    reads: [
      { arguments: ['serve', 'status'], answer: answer(status) },
      { arguments: ['serve', 'service', 'status'], answer: answer(world === 'stopped' ? serviceAbsent : serviceInstalled) },
      { arguments: ['config', 'get', 'serve'], answer: answer(world === 'pending' ? configServePending : configServe) },
      ...placeReads(),
    ],
    commands: changes(),
  }
}

/** A start preset's world and what it opens: a place, a sheet, a confirm. */
export interface ServerStart {
  readonly world: ServerWorld
  readonly place: 'server' | 'devices' | 'apps' | 'activity' | 'audit' | 'people'
  readonly sheet?: 'pair' | 'scope' | 'member'
  /** The app or member a sheet opens on. */
  readonly subject?: string
}

/** The thirteen `server…` presets but the menu, each with its world and what it opens. */
export const serverStarts: Readonly<Record<string, ServerStart>> = {
  server: { world: 'running', place: 'server' },
  'server:stopped': { world: 'stopped', place: 'server' },
  'server:pending': { world: 'pending', place: 'server' },
  'server:devices': { world: 'running', place: 'devices' },
  'server:pair': { world: 'running', place: 'devices', sheet: 'pair' },
  'server:apps': { world: 'running', place: 'apps' },
  'server:scope': { world: 'running', place: 'apps', sheet: 'scope', subject: 'Notes Helper' },
  'server:activity': { world: 'running', place: 'activity' },
  'server:audit': { world: 'running', place: 'audit' },
  'server:people': { world: 'running', place: 'people' },
  'server:member': { world: 'running', place: 'people', sheet: 'member', subject: 'Ada' },
  'server:older': { world: 'older', place: 'server' },
}

/** The world a route's preset reads: the menu's is the running one, where "Apogee Server…" shows. */
export function serverWorldOf(route: string): ServerWorld | undefined {
  if (route === 'server:menu') return 'running'
  return serverStarts[route]?.world
}
