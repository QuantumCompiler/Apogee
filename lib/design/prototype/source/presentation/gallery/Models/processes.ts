/**
 * The processes page's data (design 1r): the old BuildProcesses board, "how
 * the app runs Apogee", at 1c's frozen revision `b375fac9`, as data -- its
 * boxes where the board drew them, their words, and what joins them. Its words
 * are the board's, "SwiftUI first" among them, since it describes the Mac app
 * the design is built for; its 74 hex values are the page's tokens now, so it
 * follows the theme. Inline code is written in backticks. Under the board's
 * boxes, the Apple apps' APP-10a added the Apogee Server window, in the app's
 * own process, and launchd's `apogee serve` beside it, outside the app's
 * children: the one listener, which the app never connects to. Under that,
 * design 2a added the Claude mod's browser UI, another app's: Claude Code
 * with the mod, the mod's server outliving the session with its state file
 * beside it, the browser tab reaching only that server on 127.0.0.1, and
 * the server's `apogee` children over pipes -- nothing reaching an `apogee`
 * port.
 */

/** A line in a box: a command or a path in the code face, a note in the secondary text, plain words, or an empty line. */
export type ProcessLine = { readonly kind: 'code' | 'note' | 'plain'; readonly text: string } | { readonly kind: 'space' }

/** A box: where it sits on the 1440 × 1232 page, its title, its lines, and whether it is the app itself, drawn in the accent. */
export interface ProcessBox {
  readonly id: string
  readonly x: number
  readonly y: number
  readonly width: number
  readonly height: number
  readonly title: string
  readonly lines: readonly ProcessLine[]
  readonly app?: true
}

/** Two boxes joined by a dashed line: stacked, labelled beside it; side by side, labelled over it. */
export interface ProcessLink {
  readonly from: string
  readonly to: string
  readonly label: string
}

/** One box fanning out to several, over a bus halfway between them: a line to the bus, the bus, an arrow to each. */
export interface ProcessFan {
  readonly from: string
  readonly to: readonly string[]
  readonly label: string
}

/** The page's size, title and words. */
export const processesPage = {
  width: 1440,
  height: 1848,
  title: 'How the app runs Apogee',
  intro: 'One app process starting `apogee` children and speaking to them over their pipes. It never links Apogee and never opens a port: only `apogee serve` owns one, and that is for server deployments.',
} as const

/** The boxes, as the board drew them: the app between its own files and the media's records, and its six kinds of child on the right. */
export const processBoxes: readonly ProcessBox[] = [
  {
    id: 'files',
    x: 64,
    y: 216,
    width: 300,
    height: 120,
    title: 'The app’s own files',
    lines: [
      { kind: 'code', text: '~/Library/Application Support/Apogee' },
      { kind: 'note', text: 'themes · window layout · open sessions · watched media folders' },
    ],
  },
  {
    id: 'app',
    x: 64,
    y: 400,
    width: 300,
    height: 200,
    title: 'Apogee.app',
    app: true,
    lines: [
      { kind: 'note', text: 'SwiftUI first' },
      { kind: 'space' },
      { kind: 'plain', text: 'one process supervisor' },
      { kind: 'plain', text: 'a protocol client generated from `machine-schema.json`' },
      { kind: 'plain', text: 'stores re-read from the CLI' },
    ],
  },
  {
    id: 'records',
    x: 64,
    y: 664,
    width: 300,
    height: 136,
    title: 'Records beside the media',
    lines: [
      { kind: 'code', text: '~/Movies/Apogee/*.mp4.json' },
      { kind: 'code', text: '~/Music/Apogee/*.wav.json' },
      { kind: 'note', text: 'the media library is these files' },
    ],
  },
  {
    id: 'session',
    x: 700,
    y: 168,
    width: 676,
    height: 92,
    title: 'Each open session: one chat child, alive while it is in view or mid-turn',
    lines: [
      { kind: 'code', text: 'apogee chat --output-format stream-json --input-format stream-json --resume ‹id›' },
      { kind: 'note', text: 'in: user, answer, attach, cancel · out: the turn’s events, a question, then result or error' },
    ],
  },
  {
    id: 'task',
    x: 700,
    y: 308,
    width: 676,
    height: 92,
    title: 'Each task the app starts: one task run child',
    lines: [
      { kind: 'code', text: 'apogee task run "‹goal›" --tools --allow … --rounds 8 --output-format stream-json' },
      { kind: 'note', text: 'task_started, task_plan, task_round, task_finished around each round’s events' },
    ],
  },
  {
    id: 'media',
    x: 700,
    y: 448,
    width: 676,
    height: 92,
    title: 'Each clip, composition or speech: one run',
    lines: [
      { kind: 'code', text: 'apogee video generate | video compose | voice say … --output-format json' },
      { kind: 'note', text: 'its document when it ends · progress is stderr text (G11) · a project file re-read as it saves' },
    ],
  },
  {
    id: 'reads',
    x: 700,
    y: 588,
    width: 676,
    height: 92,
    title: 'Reads: one-shot, run again after every change the app makes',
    lines: [
      { kind: 'code', text: 'models list | info | status · chats list · task list | status · check · graph … --output-format json' },
      { kind: 'note', text: 'no push channel: the app knows what it changed, so it reads that back' },
    ],
  },
  {
    id: 'changes',
    x: 700,
    y: 728,
    width: 676,
    height: 92,
    title: 'Changes: one command each, the one a person would type',
    lines: [
      { kind: 'code', text: 'config set-* · models pull | delete | rename · chats title | delete · auth add · train setup --with …' },
      { kind: 'note', text: 'an API key goes to auth add on stdin, never on a command line' },
    ],
  },
  {
    id: 'machine',
    x: 700,
    y: 868,
    width: 676,
    height: 92,
    title: 'The machine, while the system monitor is open',
    lines: [
      { kind: 'code', text: 'apogee system --output-format json, every 2 s' },
      { kind: 'note', text: 'plus the memory of the app’s own children, which only the app knows' },
    ],
  },
  {
    id: 'serverWindow',
    x: 64,
    y: 864,
    width: 300,
    height: 120,
    title: 'The Apogee Server window',
    lines: [
      { kind: 'note', text: 'on the Mac that serves only, in the app’s own process' },
      { kind: 'plain', text: 'its reads and changes are the app’s children, over pipes, as every place’s' },
    ],
  },
  {
    id: 'launchd',
    x: 64,
    y: 1048,
    width: 300,
    height: 120,
    title: 'launchd, outside the app',
    lines: [
      { kind: 'plain', text: 'the person’s LaunchAgent' },
      { kind: 'code', text: 'apogee serve service install' },
      { kind: 'note', text: 'run as a change, never held as a child' },
    ],
  },
  {
    id: 'serve',
    x: 700,
    y: 1048,
    width: 676,
    height: 120,
    title: 'apogee serve: the one listener, never the app’s child',
    lines: [
      { kind: 'code', text: 'serve status | reload | activity · devices · apps · audit list · people · usage --output-format json' },
      { kind: 'note', text: 'what the server window runs to read and change it, as the reads and changes above; it outlives the app' },
      { kind: 'note', text: 'its port is for paired devices and apps; the app never connects to it, even on this Mac' },
    ],
  },
  {
    id: 'claudeCode',
    x: 64,
    y: 1296,
    width: 300,
    height: 120,
    title: 'Claude Code, with the Apogee mod',
    lines: [
      { kind: 'code', text: '/apogee web' },
      { kind: 'note', text: 'the pane’s glance: Open, Copy link, Stop' },
      { kind: 'note', text: 'the mod’s own code opens no port' },
    ],
  },
  {
    id: 'browserTab',
    x: 64,
    y: 1480,
    width: 300,
    height: 120,
    title: 'The browser tab',
    lines: [
      { kind: 'code', text: 'http://127.0.0.1:‹port›/' },
      { kind: 'note', text: 'talks only to the mod’s server, with its session' },
    ],
  },
  {
    id: 'webServer',
    x: 700,
    y: 1296,
    width: 676,
    height: 304,
    title: 'The mod’s server: outlives the session, never Claude Code’s child',
    lines: [
      { kind: 'code', text: 'python3 -E -s web/server/main.py start --binary ‹path› --channel ‹channel›' },
      { kind: 'space' },
      { kind: 'plain', text: 'one per machine and channel, reused by every session' },
      { kind: 'plain', text: 'listens on 127.0.0.1 only, behind a per-launch token' },
      { kind: 'plain', text: 'stops by itself after 30 minutes with no tab' },
      { kind: 'space' },
      { kind: 'code', text: 'web.json' },
      { kind: 'note', text: 'its state beside it: port, binary, tabs, jobs, heartbeat' },
    ],
  },
  {
    id: 'webApogee',
    x: 700,
    y: 1664,
    width: 676,
    height: 120,
    title: 'The server’s apogee children, over pipes',
    lines: [
      { kind: 'code', text: 'version · models list | status · train status | versions | pipeline attach · graph … · knowledge list | query' },
      { kind: 'note', text: 'and train promote | rollback once the page’s dialog is answered' },
      { kind: 'note', text: 'the browser never talks to apogee, and nothing reaches an apogee port' },
    ],
  },
]

/** The app's own files and the media's records, each joined to the app by a dashed line; launchd to the server it keeps running (APP-10a); and the mod's: Claude Code and the browser tab to the mod's server, and the server to its `apogee` children (design 2a). */
export const processLinks: readonly ProcessLink[] = [
  { from: 'files', to: 'app', label: 'writes' },
  { from: 'app', to: 'records', label: 'reads' },
  { from: 'launchd', to: 'serve', label: 'starts and keeps running' },
  { from: 'claudeCode', to: 'webServer', label: 'starts once, then reuses' },
  { from: 'browserTab', to: 'webServer', label: 'reads and asks, on 127.0.0.1' },
  { from: 'webServer', to: 'webApogee', label: 'starts, over pipes' },
]

/** The app starting its children. */
export const processFan: ProcessFan = { from: 'app', to: ['session', 'task', 'media', 'reads', 'changes', 'machine'], label: 'starts, over pipes' }
