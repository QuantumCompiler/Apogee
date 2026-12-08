/**
 * The browser page's sections and words (design 2a), as plain data: the
 * pane's sections in its order (the mod's `EVERY_DOCUMENT`, jobs first), the
 * read each one draws, its key, and the words the page says for a state.
 * The page is the mod's (3b builds it as `web/static/`); these are the words
 * it copies.
 */

/** A read the page makes, by the mod server's row name (3a's command table). */
export type WebRead = 'version' | 'roles' | 'models' | 'training' | 'ledger' | 'graphs' | 'knowledge'

/** The reads in the order the page makes them: the header's, then the sections' in the pane's order. */
export const webReads: readonly WebRead[] = ['version', 'roles', 'models', 'training', 'ledger', 'graphs', 'knowledge']

/** The argv each read runs after the binary, as 3a's command table holds it (without `--output-format json`, which the reader adds). */
export const webReadArgs: Readonly<Record<WebRead, readonly string[]>> = {
  version: ['version'],
  roles: ['models', 'status'],
  models: ['models', 'list'],
  training: ['train', 'status'],
  ledger: ['train', 'versions'],
  graphs: ['graph', 'list'],
  knowledge: ['knowledge', 'list'],
}

/** A section of the page, top to bottom. */
export type WebSection = 'jobs' | 'roles' | 'models' | 'training' | 'ledger' | 'graphs' | 'knowledge'

/** Each section: its heading, its key, and the read it draws (jobs is the server's own list). */
export const webSections: ReadonlyArray<{ readonly section: WebSection; readonly title: string; readonly key: string; readonly read?: WebRead }> = [
  { section: 'jobs', title: 'Running now', key: '1' },
  { section: 'roles', title: 'Roles', key: '2', read: 'roles' },
  { section: 'models', title: 'Backends and models', key: '3', read: 'models' },
  { section: 'training', title: 'Training', key: '4', read: 'training' },
  { section: 'ledger', title: 'Version ledger', key: '5', read: 'ledger' },
  { section: 'graphs', title: 'Graphs', key: '6', read: 'graphs' },
  { section: 'knowledge', title: 'Knowledge', key: '7', read: 'knowledge' },
]

/** The page's own keys: Read again, and one per section (it scrolls there). Single keys, never taken while a field has focus. */
export const webKeys = { readAgain: 'r', search: '/' } as const

/** How many of the newest records the Knowledge section shows: as many as `/apogee knowledge` answers with (the pane's `NEWEST_RECORDS`). */
export const newestRecords = 5

/** How often the training read is made again while a pipeline runs, in milliseconds: 5 s (mod 3c's poll). */
export const trainingPollMilliseconds = 5_000

/** The releases each word arrived with, as an older binary's line names them. */
export const since = {
  graphs: '0.2.2',
  roles: '0.2.4',
  attach: '0.2.4',
} as const

/** The page's words for its states. */
export const webWords = {
  title: 'Apogee',
  readAgain: 'Read again',
  reading: (what: string) => `Reading ${what}…`,
  staleLead: (age: string) => `Shown as read ${age} ago; the latest read failed:`,
  older: (what: string, words: string, release: string | undefined, version: string) =>
    release === undefined ? `This apogee (${version}) is too old to ${what}: it refused ${words}.` : `This apogee (${version}) is too old to ${what}: ${words} came with apogee ${release}.`,
  /** How to update, by channel: the mod's `INSTALL_LINE` and `DEV_INSTALL_LINE`. */
  update: (channel: string | undefined) => `Update it with: ${channel === 'dev' ? 'make -C lib/src/cli install MODE=dev' : 'curl -fsSL https://raw.githubusercontent.com/QuantumCompiler/Apogee/stable/lib/scripts/install.sh | bash'}`,
  noJobs: 'Nothing running: Promote and Roll back run here once you confirm them.',
  rolesTextual: 'As this apogee says them (each role’s backend arrives as data with apogee 0.2.4):',
  noModels: 'No backends configured and no models stored.',
  noTraining: 'Nothing trained yet: no runs, no pipeline, no cycle.',
  noCycle: 'The cycle hasn’t run.',
  noLedger: 'No version promoted yet.',
  noGraphs: 'No graph yet: none is configured, and no collection holds one.',
  noRecords: 'No knowledge records yet.',
  moreRecords: (count: number, db: string) => `${count} more ${count === 1 ? 'record' : 'records'} in ${db}: search below finds the ones that answer a question.`,
  liveOlder: 'Live progress of a run another process started arrives with apogee 0.2.4 (train pipeline attach). Until then, its stages as train status says them, read every 5 s while this tab is open; no chart.',
  liveWaiting: 'Following the pipeline: no iteration yet.',
  searchLabel: 'Search the records',
  searchHint: 'A question, in your words',
  searchButton: 'Search',
  noMatch: 'No record answers that.',
  graphFrameTitle: (name: string) => `The graph ${name}, as apogee exports it`,
  copied: 'Copied the link. It opens this page once; the address bar then drops it.',
} as const
