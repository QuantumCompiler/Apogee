// The mod's contract: the values it keeps in $.state, declared once.
// plugin.json names this file as "types"; every layer imports its types from
// here (type-only), and it imports nothing itself.

/** Where a candidate binary came from: the person's override or a channel's place. */
export type ApogeeSource = 'override' | 'release' | 'dev' | 'test'

/** A place discovery looked and passed over, and why. */
export type ApogeeSkipped = {
  /** Where it looked, as the person would type it (`~/.local/bin/apogee`). */
  path: string
  source: ApogeeSource
  /** Why it was passed over: `not installed`, why it could not be looked at, or what `version` did. */
  reason: string
}

/** What discovery left: the binary that answered, or every place passed over. */
export type ApogeeBinary =
  | {
      kind: 'found'
      /** The absolute path run. */
      path: string
      source: ApogeeSource
      /** `0.2.0`, the second word of the version line. */
      version: string
      /** The whole first line `version` printed. */
      versionLine: string
      /** The channel the binary says it is (`channel: dev`), when it says one. */
      channel?: string
      skipped: ApogeeSkipped[]
    }
  | { kind: 'not-found'; skipped: ApogeeSkipped[] }

/** The binary as the session knows it. */
export type ApogeeBinaryState = {
  /** What discovery found when it last looked; absent before it has. */
  binary?: ApogeeBinary
  /** True once the not-installed condition was said this session. */
  isAbsenceSaid: boolean
}

/**
 * One backend `apogee_complete` may name, and the most tokens a call of it
 * generates: its own bound (1024, or the entry's own `max_tokens` when lower).
 * `isBoundUnsaid` marks a served backend whose own bound the server's listing
 * did not say: `maxTokens` is then the widest the server takes, and the server
 * holds the backend to its own.
 */
export type ApogeeCompleteBackend = { name: string; maxTokens: number; isBoundUnsaid?: true }

/**
 * How `apogee_complete` reaches the model: the server's own `complete`, where
 * the person's config lists it under a backend's `mcp_serve:` (54b), else the
 * one-shot `apogee complete -m <backend>`.
 */
export type ApogeeCompletePlumbing = 'served' | 'cli'

/** The tools the session was given, as the session start offered them. */
export type ApogeeToolsState = {
  /** The served tools registered, by the server's own names (`models_list`, ...). */
  served: string[]
  /** Why the server's tools are not registered, when they are not. */
  servedRefusal?: string
  /** `apogee_complete` as offered; absent when it is not. */
  complete?: { plumbing: ApogeeCompletePlumbing; backends: ApogeeCompleteBackend[] }
  /** Why `apogee_complete` is not offered, when it is not. */
  completeRefusal?: string
}

/** What a job is: a completion, or one of the two confirmed commands. */
export type ApogeeJobKind = 'complete' | 'promote' | 'rollback'

/** A long run the mod launched and did not wait on (the async law). */
export type ApogeeJob = {
  /** `complete-1`, `promote-2`: the kind and a count. */
  id: string
  kind: ApogeeJobKind
  /** What runs, as the person reads it. */
  title: string
  /** Running; ended, well or not; or lost, its copy of the mod replaced while it ran. */
  state: 'running' | 'done' | 'failed' | 'lost'
  /** Milliseconds since the epoch, by `$.clock`. */
  startedAt: number
  endedAt?: number
  /** The answer (a completion's) or what the command printed. */
  text?: string
  /** Why it failed or was lost. */
  reason?: string
}

/** The jobs of the session, newest last, and the count the next id takes. */
export type ApogeeJobsState = { jobs: ApogeeJob[]; count: number }

/** The status line's reading: the active backend, its promoted version and the run state. */
export type ApogeeStatusReading = {
  /** The backend the chat role resolves to, or none configured; absent when `models status` did not say. */
  backend?: { kind: 'set'; name: string } | { kind: 'unset' }
  /** The active promoted version of that backend; absent when it has none. */
  version?: number
  /** The run state, said (`idle`, `training: 1 run, pipeline nightly`); absent when `train status` did not say. */
  run?: string
  /** What the documents lacked, each `<document> <field>`. */
  missing: string[]
}

/** The status line as last read. */
export type ApogeeStatusState = {
  /** The last reading that succeeded; absent before one has. */
  reading?: ApogeeStatusReading
  /** When it was read (ms, by `$.clock`). */
  readAt?: number
  /** Why the latest attempt failed, when it did. */
  failure?: string
  /** When the latest attempt was made. */
  attemptAt?: number
}

/** One row of `models list`: a backend, or a stored model with what runs it. */
export type ApogeeModelRow = {
  /** The backend's name, `(not configured)` for a stored set no backend runs. */
  backend: string
  /** `llamacpp`, `mlx`, `anthropic`, ... or `-`. */
  backendType: string
  model: string
  /** `local` or `cloud`: the table's section the row sits in. */
  section: string
  /** Where the row stands: `ok`, `unreadable`, `no key`, ... */
  state: string
  note?: string
  /**
   * What an MLX model is (`chat`, `vision`, `embedding`, `drafter`, `voice`,
   * `video`, ...), where the CLI says (since its 53e); absent on every other row.
   */
  kind?: string
}

/** `models list`: every row. */
export type ApogeeModelsList = { rows: ApogeeModelRow[] }

/** One `label: value` line of `models status`. */
export type ApogeeRoleField = { field: string; value: string }

/** `models status`: which backend each role resolves to, in order. */
export type ApogeeModelsStatus = { fields: ApogeeRoleField[] }

/** One training run, as `train status` lists it. */
export type ApogeeRunSummary = {
  id: string
  /** `running`, `complete`, `failed`, `cancelled`, ... */
  status: string
  method?: string
  startedAt?: string
  finishedAt?: string
  /** Whether its eval gate passed, where it was gated. */
  evalPassed?: boolean
  /** The gate's score, where it was gated. */
  evalScore?: number
}

/** One backend's versions headline in `train status`: which promoted version it runs. */
export type ApogeeVersionHeadline = { backend: string; activeVersion?: number; kept?: number; total?: number }

/** The newest pipeline run. */
export type ApogeePipelineHeadline = { id: string; specName?: string; status?: string; stages?: number; passed?: number }

/** The cycle's headline, once a pass has written its history. */
export type ApogeeCycleHeadline = { backend?: string; isHalted?: boolean; haltReason?: string }

/** `train status`: the runs, each backend's versions headline, the pipelines and the cycle. */
export type ApogeeTrainStatus = {
  /** The ids of the runs running now. */
  running: string[]
  recentRuns: ApogeeRunSummary[]
  versions: ApogeeVersionHeadline[]
  /** The pipeline a live process runs now, if any. */
  activePipeline?: string
  /** Whether a running cycle pass holds the cycle's lock. */
  isCycleActive?: boolean
  runs?: number
  pipelines?: number
  latestPipeline?: ApogeePipelineHeadline
  cycle?: ApogeeCycleHeadline
  /** Why the cycle's history could not be read (`cycle_error`, 57h): `cycle` is then absent though a history exists. */
  cycleError?: string
  /** The path of the lock a dead pass left (`stale_lock`, 57g): `train cycle run` refuses until it is removed. */
  staleLock?: string
}

/**
 * One promoted version of a ledger (`train versions`), with the fields it
 * carries and none it does not: what it is (a GGUF file, an MLX directory, or
 * an adapter over the pinned base), when, its gate, and whether retention
 * pruned it.
 */
export type ApogeeVersionEntry = {
  version?: number
  runId: string
  /** Its weights: `gguf_path`, `mlx_path` or `adapter_path`, whichever it names. */
  weights?: { kind: 'gguf' | 'mlx' | 'adapter'; path: string }
  /** The base an adapter version was pinned to. */
  baseSha256?: string
  promotedAt: string
  evalScore?: number
  evalPassed?: boolean
  /** Where its gate scored it, when that was the quantized base it serves on. */
  evalScoredOn?: string
  /** When retention removed its weights; the entry stays as history. */
  prunedAt?: string
  fusedPath?: string
}

/** One backend's version ledger: its active version and every version promoted, in the document's order. */
export type ApogeeLedger = { backend: string; activeVersion?: number; versions: ApogeeVersionEntry[] }

/** `train versions`: every ledger, in the document's order. */
export type ApogeeTrainVersions = { ledgers: ApogeeLedger[] }

/**
 * One graph `graph list` names (the CLI's 58b): a named graph of the config
 * or a collection's own, whether it is built, its size, and when a build last
 * extracted or parsed a source.
 */
export type ApogeeGraphRow = {
  name: string
  /** `named` or `collection`: which of graph_query's `graph` and `collection` takes the name. */
  kind: string
  isBuilt?: boolean
  nodes?: number
  edges?: number
  /** RFC 3339 UTC; absent when no build has stamped one. */
  lastBuild?: string
  /** Why its store could not be read, where it could not. */
  error?: string
}

/** `graph list`: every graph, named graphs first, in the document's order. */
export type ApogeeGraphList = { graphs: ApogeeGraphRow[] }

/** One knowledge record, as `knowledge list` and `knowledge query` carry it: the why, what was chosen, its branch, and when. */
export type ApogeeKnowledgeRecord = {
  /** `kr-<UTC timestamp>-<6 hex>`. */
  id: string
  /** The why, in the participants' words. */
  intent: string
  /** What was chosen. */
  decision: string
  /** Its branch: `shipped`, `rejected` or `superseded`. */
  status: string
  /** `program`, `product`, `project`, `ux` or `eng`; '' where none was said. */
  discipline: string
  /** The artifact it produced (a ticket, a commit); '' for none. */
  link: string
  /** When it was captured, RFC 3339 UTC, as the document gives it. */
  timestamp: string
  /** The record it replaces, where it replaces one. */
  supersedes?: string
}

/** `knowledge list`: the collection read and its records, newest first, as the CLI lists them. */
export type ApogeeKnowledgeList = { db: string; records: ApogeeKnowledgeRecord[] }

/**
 * One document the pane shows, as last read: the last good read and what it
 * lacked, when, and why the latest attempt failed when it did (the last good
 * read is kept beside it, its age said).
 */
export type ApogeePaneRead<T> = {
  value?: T
  missing: string[]
  readAt?: number
  failure?: string
  /** The latest attempt failed because the binary predates the read: its own parser refused the read's words. */
  isOlderBinary?: true
  attemptAt?: number
}

/**
 * The pane's documents as last read (read back, never mirrored), and the run
 * whose promotion target the person is picking, when they are.
 */
export type ApogeePaneState = {
  models?: ApogeePaneRead<ApogeeModelsList>
  roles?: ApogeePaneRead<ApogeeModelsStatus>
  training?: ApogeePaneRead<ApogeeTrainStatus>
  ledger?: ApogeePaneRead<ApogeeTrainVersions>
  /** The Knowledge section's graphs (`graph list`, since 2b). */
  graphs?: ApogeePaneRead<ApogeeGraphList>
  /** The Knowledge section's records (`knowledge list`, since 2b). */
  knowledge?: ApogeePaneRead<ApogeeKnowledgeList>
  /** The run Promote was pressed on, its backend still to pick. */
  promoting?: string
}

/** The platform the engine runs on, as `$.session.info()` says it. */
export type ApogeePlatform = 'macos' | 'windows' | 'wsl' | 'linux' | 'unknown'

/** A place the Python ladder looked, and what it answered (`not set`, `not found`, `3.8.9, older than 3.9`). */
export type ApogeePythonTried = { path: string; answered: string }

/** The Python the browser UI's server runs on (since 3d): the first on the ladder at 3.9 or later, or every place tried. */
export type ApogeePython = { kind: 'found'; path: string; version: string; tried: ApogeePythonTried[] } | { kind: 'none'; tried: ApogeePythonTried[] }

/**
 * The web server's state file (`web.json`, shape `web-1`, 3a's) as read
 * through `$.fs`: where it listens, the binary it drives, its Python, since
 * when, its heartbeat, its tabs and jobs. `url` is the launch link, made
 * from `port` and the file's token (3a: valid for the server's life).
 */
export type ApogeeWebServer = {
  port: number
  url: string
  pid?: number
  binary: { path: string; channel: string; version: string }
  python?: { path: string; version: string }
  startedAt: string
  heartbeatAt: string
  tabs: number
  jobs: number
  idleStopSeconds: number
}

/**
 * The browser UI as the session knows it (since 3d): the platform, the
 * Python found or every place tried, the server as last read (none when
 * `web.json` is absent, and when its heartbeat is older than 30 s, said as
 * not running), whether a start is under way, and the last thing said of a
 * start, a stop, an Open or a Copy link.
 */
export type ApogeeWebState = {
  platform?: ApogeePlatform
  python?: ApogeePython
  /** The state file as last read: a server, none, or why it could not be read. */
  server?: { kind: 'running'; server: ApogeeWebServer } | { kind: 'stale'; server: ApogeeWebServer } | { kind: 'none' } | { kind: 'unreadable'; reason: string }
  readAt?: number
  isStarting?: true
  said?: string
}

declare module 'claude-code' {
  interface PluginState {
    apogee: {
      binary: Shaped<ApogeeBinaryState>
      tools: Shaped<ApogeeToolsState>
      jobs: Shaped<ApogeeJobsState>
      status: Shaped<ApogeeStatusState>
      pane: Shaped<ApogeePaneState>
      web: Shaped<ApogeeWebState>
    }
  }
}
