// The page's sections, reads and words, copied from design 2a
// (lib/design/prototype/source/presentation/mod/Models/WebWords.ts): the
// pane's sections in its order, jobs first, the read each one draws, its
// key, and the words the page says for a state. Where 3b said less than the
// design (a word pointing at 3c's or 3e's controls), its MILESTONES entry
// says so; 3c restored the Jobs section's words with Promote and Roll back,
// and 3e the Knowledge section's with search.

/** The reads the page makes, by the server's row name (3a's command table), in the order it makes them. */
export const READS = ['version', 'roles', 'models', 'training', 'ledger', 'graphs', 'knowledge']

/** Each read's words after the binary, as the section heads name them (the server adds `--output-format json`). */
export const READ_WORDS = {
  version: ['version'],
  roles: ['models', 'status'],
  models: ['models', 'list'],
  training: ['train', 'status'],
  ledger: ['train', 'versions'],
  graphs: ['graph', 'list'],
  knowledge: ['knowledge', 'list'],
}

/** Each section, top to bottom: its heading, its key, and the read it draws (jobs is the server's own list). */
export const SECTIONS = [
  { section: 'jobs', title: 'Running now', key: '1' },
  { section: 'roles', title: 'Roles', key: '2', read: 'roles' },
  { section: 'models', title: 'Backends and models', key: '3', read: 'models' },
  { section: 'training', title: 'Training', key: '4', read: 'training' },
  { section: 'ledger', title: 'Version ledger', key: '5', read: 'ledger' },
  { section: 'graphs', title: 'Graphs', key: '6', read: 'graphs' },
  { section: 'knowledge', title: 'Knowledge', key: '7', read: 'knowledge' },
]

/** The page's own key: Read again (the sections' keys are SECTIONS'). Never taken while a field has focus. */
export const READ_AGAIN_KEY = 'r'

/** The search's key (design 2a's webKeys.search): it puts the cursor in Knowledge's search box. */
export const SEARCH_KEY = '/'

/** How many hubs the opened graph lists (design 2a's graphsFace). */
export const HUBS_SHOWN = 5

/** How many of the newest records the Knowledge section shows (the pane's NEWEST_RECORDS). */
export const NEWEST_RECORDS = 5

/** How often the training read is made again while the tab is visible: the pane's PANE_POLL_MS. */
export const POLL_MS = 15_000

/** How often while a pipeline runs (the mod's 3c; design 2a's trainingPollMilliseconds). */
export const LIVE_POLL_MS = 5_000

/** The release each read's words arrived with, where an older binary's line names it. */
export const SINCE = { graphs: '0.2.2' }

/** How to update, by channel: the mod's INSTALL_LINE and DEV_INSTALL_LINE, never `apogee update`. */
const INSTALL = 'curl -fsSL https://raw.githubusercontent.com/QuantumCompiler/Apogee/stable/lib/scripts/install.sh | bash'
const DEV_INSTALL = 'make -C lib/src/cli install MODE=dev'

/** The page's words for its states. */
export const WORDS = {
  title: 'Apogee',
  readAgain: 'Read again',
  readingNow: 'Reading…',
  reading: (what) => `Reading ${what}…`,
  staleLead: (age) => `Shown as read ${age} ago; the latest read failed:`,
  older: (what, words, release, version) =>
    release === undefined ? `This apogee (${version}) is too old to ${what}: it refused ${words}.` : `This apogee (${version}) is too old to ${what}: ${words} came with apogee ${release}.`,
  update: (channel) => `Update it with: ${channel === 'dev' ? DEV_INSTALL : INSTALL}`,
  noJobs: 'Nothing running: Promote and Roll back run here once you confirm them.',
  rolesTextual: 'As this apogee says them (each role’s backend arrives as data with apogee 0.2.4):',
  noModels: 'No backends configured and no models stored.',
  noTraining: 'Nothing trained yet: no runs, no pipeline, no cycle.',
  noCycle: 'The cycle hasn’t run.',
  noLedger: 'No version promoted yet.',
  noGraphs: 'No graph yet: none is configured, and no collection holds one.',
  noRecords: 'No knowledge records yet.',
  moreRecords: (count, db) => `${count} more ${count === 1 ? 'record' : 'records'} in ${db}: search below finds the ones that answer a question.`,
  lacked: (read, missing) => `${read} lacked: ${missing.join(', ')}`,
  // The confirmation and the actions (3c; design 2a's ConfirmDialog).
  promoteTo: 'Promote to',
  runsExactly: 'Runs exactly',
  planning: 'Asking the server for the command…',
  runIt: 'Run it',
  cancel: 'Cancel',
  dismiss: 'Dismiss',
  busyLabel: (what) => `${what} is running…`,
  live: (pipeline) => `Live: ${pipeline}`,
  // The richer views (3e; design 2a's WebWords).
  open: 'Open',
  close: 'Close',
  graphFrameTitle: (name) => `The graph ${name}, as apogee exports it`,
  searchLabel: 'Search the records',
  searchHint: 'A question, in your words',
  searchButton: 'Search',
  searching: (question) => `Searching the records for “${question}”…`,
  bestFirst: (question, retriever) => `Best first for “${question}”${retriever === undefined ? '' : ` · ${retriever}`}`,
  noMatch: 'No record answers that.',
  undated: 'promoted when, not said',
}

/** An age, as the mod's ageText says it: `40 s`, `1 min`, `2 h`. */
export function ageText(milliseconds) {
  const seconds = Math.round(milliseconds / 1000)
  if (seconds < 60) return `${seconds} s`
  const minutes = Math.round(seconds / 60)
  return minutes < 60 ? `${minutes} min` : `${Math.round(minutes / 60)} h`
}

/** A time the CLI printed (UTC), as the page says it: `2026-12-08 05:59`. */
export function stamp(iso) {
  return /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}/.test(iso) ? `${iso.slice(0, 10)} ${iso.slice(11, 16)}` : iso
}

/** `1 run`, `2 runs`. */
export function plural(count, one, many = `${one}s`) {
  return `${count} ${count === 1 ? one : many}`
}
