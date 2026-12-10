import BusinessJobs
import BusinessReads
import BusinessSession
import DataDiscovery
import DataPreferences
import DataProtocol
import Foundation
import Observation
import PresentationSession

/// The Sessions place: the saved conversations, the one open, and the
/// inspector beside it.
///
/// Two laws from the design, kept here (SwiftUI-free, ADR 0002):
/// - **One live chat child.** Exactly one session has a child at a time, in
///   every window: opening another ends the current one's first -- a launch
///   still locating its binary called off, its child gone -- before the next
///   is made. Leaving the place pauses an idle session -- its child ends and
///   its model is freed -- or, mid-turn, once its turn ends; coming back
///   resumes it with `--resume`. A conversation nothing of which is written
///   can't be resumed, so it is never paused: it stays the one live child,
///   and a switch away asks first. The window closing and the app quitting
///   end it too, and nothing starts again until the place is opened anew.
/// - **Read back; don't mirror.** The list is `chats list` as last read --
///   read again on focus, after every turn and after every change the app
///   makes -- and nothing else.
@MainActor
@Observable
public final class SessionLibraryViewModel {
    public enum Listing: Equatable {
        case notRead
        case reading
        case read
        /// The read failed, in the CLI's words.
        case failed(String)
        /// No apogee binary was found; the session window says how to install.
        case missing
    }

    /// A change that waits on the person's word.
    public enum Pending: Equatable {
        /// A turn is running in the open session: stop it to open `target`?
        case stopTurn(for: Target)
        /// The open session is a private conversation that can't be reopened
        /// (`SessionViewModel.isLostIfEnded`): end it to open `target`, or
        /// keep it running?
        case endPrivate(for: Target)
        /// Delete this saved conversation? It cannot be undone.
        case delete(ChatSummary)
        /// Compact this saved conversation -- its history folded into a
        /// summary -- as `chats compact` does (GUI 4k)?
        case compact(ChatSummary)
        /// Forget every chat summary recall holds -- every transcript stays --
        /// as `chats recall --forget` does (GUI 4k)?
        case forgetRecall
    }

    /// A saved conversation's details, for the sheet that shows them (GUI
    /// 4k): `chats info`'s document, typed, from the CLI's M31 (GUI M15);
    /// else its text, run as a command and read a `label: value` a line.
    public struct ChatInfo: Equatable, Identifiable {
        public let chat: ChatSummary
        /// What the sheet lists: the typed facts, or the text's lines.
        public let fields: [Field]
        /// Why they could not be read, in the CLI's words.
        public let failure: String?
        /// The typed facts, where the binary answered with its document;
        /// `nil` read from the text.
        public let details: ChatDetails?
        public var id: String { chat.id }
    }

    /// What to open.
    public enum Target: Equatable {
        case new
        /// A session that writes nothing: `--private` where the build has it
        /// (the CLI's 52d), else `--no-recall` and deleted when it closes.
        case privately
        case chat(String)
        /// `apogee execute`, as its door's sheet launches it.
        case execute(ChatLaunch)
    }

    /// The execute door (the CLI's 27s, 41a-41c; the TUI's picker door, ADR
    /// 0011): `apogee execute` under a suite or bare on one model, opened in a
    /// folder -- a project's context and the coder persona come with one, said
    /// by the session's own notices -- and the suite's symphonies offered to
    /// its chat model with `--orchestrate`.
    public struct ExecuteForm: Equatable, Sendable {
        /// `--suite`; `nil` leaves it to the config: its default suite, else
        /// bare on the model.
        public var suite: String?
        /// `-m`; empty is the suite's chat member, or the default backend.
        public var model = ""
        /// The folder it opens in; the home folder when `nil`.
        public var folder: URL?
        /// `--orchestrate`, a suite's alone.
        public var orchestrate = false

        public init() {}

        /// The launch, as typed: orchestrate only where `orchestrates` says
        /// a suite is there to offer.
        public func launch(orchestrates: Bool) -> ChatLaunch {
            let model = model.trimmingCharacters(in: .whitespaces)
            return ChatLaunch(
                settings: model.isEmpty ? nil : RunSettings(model: model),
                execute: ChatLaunch.Execute(suite: suite, orchestrate: orchestrate && orchestrates), folder: folder)
        }
    }

    public private(set) var chats: [ChatSummary] = []
    public private(set) var listing: Listing = .notRead
    /// What the list is filtered by: a part of a name, any case.
    public var query = ""
    /// The open session.
    public private(set) var current: SessionViewModel
    public private(set) var pending: Pending?
    /// The roles, as `models status` reads them under the open session's own
    /// suite (GUI 6b), for the inspector -- never the suite and its
    /// footprint, which the Suite line says. A read that fails leaves none of
    /// an earlier one: its suite may not be the one the Suite line says.
    public private(set) var roles: [Field] = []
    public private(set) var rolesFailure: String?
    /// The last change that failed, in the CLI's words.
    public private(set) var failure: String?
    /// Moves when the person asked to search (⇧⌘F): the field takes focus.
    public private(set) var searchRequests = 0
    /// The saved conversation being renamed: the sheet's.
    public var renaming: ChatSummary?
    public var inspectorOpen: Bool {
        didSet { preferences.inspectorOpen = inspectorOpen }
    }
    /// The inspector's width in points, as the person last dragged it.
    public private(set) var inspectorWidth: Double

    public func setInspectorWidth(_ width: Double) {
        inspectorWidth = min(max(width, 280), 560)
        preferences.inspectorWidth = inspectorWidth
    }
    /// Says one line in the window's toast.
    public var say: (@MainActor (String) -> Void)?
    /// The execute door's sheet, open, and what it says.
    public var executeDoorOpen = false
    public var executeForm = ExecuteForm()
    /// The configured suites, `config get suites` as last read.
    public private(set) var suites: [String] = []
    /// `models.default_suite`: empty when none is set, `nil` unread.
    public private(set) var defaultSuite: String?
    /// A saved conversation's details, read for its sheet; `nil` when none is
    /// shown.
    public var info: ChatInfo?
    /// What recall holds of earlier chats, in the count line `chats recall`
    /// says it in -- how many summaries, and where -- read for the inspector
    /// on a binary with the CLI's 52e; `nil` unread. Since the CLI's M31 the
    /// summaries themselves are `recallListing`.
    public private(set) var recall: String?
    /// Why recall's holdings could not be read, in the CLI's words.
    public private(set) var recallFailure: String?
    /// The summaries themselves, where the binary lists them (the CLI's
    /// M31): each one's name and date in the inspector, its text on
    /// selection, and every one named in Forget's question. `nil` read as
    /// text.
    public private(set) var recallListing: RecallListing?
    /// The summary chosen in the inspector, by its chat; its text is shown.
    public private(set) var recallSelection: String?
    /// How a binary's file is told apart -- a rebuild installed where it
    /// stood -- so its vocabulary is asked again (GUI 4k). A test hands in
    /// its own.
    public var fingerprint: @Sendable (URL) -> BinaryFingerprint? = { BinaryFingerprint(of: $0) }
    /// A binary the library adopted after launch -- one a session's own
    /// locate found, Try again's, while the library had none or another
    /// (GUI 6b) -- handed up so every place is given it, as at launch.
    public var binaryAdopted: (@MainActor (URL) async -> Void)?
    /// The saved chats being compacted, by their id: each one's run as its
    /// supervised job said it (GUI 6b). A row in it is busy, and can be
    /// stopped.
    public private(set) var compactions: [String: JobProgress] = [:]
    /// The person's override, passed over by discovery while another binary
    /// answered -- its path and why -- so the app says it runs another binary
    /// than the one it was pointed at: once at launch, and in Settings ›
    /// General beside the binary in use (4c). `nil` when the override was
    /// used, is unset, or nothing answered.
    public private(set) var skippedOverride: (path: String, reason: String)?

    private let starter: any ChatStarting
    private let runner: any CommandRunning
    /// Where a saved chat's compaction runs: the app's jobs core, so it is
    /// supervised, listed for the monitor and stopped by quit (GUI 6b).
    private let jobs: any JobStarting
    private let preferences: Preferences
    private let now: () -> Date
    private var found: FoundBinary?
    private var kinds: [String: ModelKind] = [:]
    /// The configured backends a chat runs on, from `models list` (M4).
    private var backends: [String] = []
    /// Which of them `models list` states are base models (the CLI's APG-28).
    public private(set) var baseModels: Set<String> = []
    /// The server's vendor-CLI entries, not offered to chat there (GUI 7c).
    public private(set) var notServed: [String] = []
    private var modelsRead = false
    /// The line types the last session announced: whether this build has
    /// the CLI's 52d (`set`, `detach`, `compact` -- and `chat --private`).
    private var lastAccepts: [String]?
    /// The event types the last session announced: whether this build streams
    /// a long job's progress (the CLI's 52b announces `job`).
    private var lastEvents: [String]?
    /// The vocabulary's date the last session announced.
    private var lastSchema: String?
    /// The binary's file when its vocabulary was asked (`__machine-schema`).
    private var askedOf: BinaryFingerprint?
    /// The vocabulary ask in flight, which every `checkBinary` joins (GUI
    /// 6b): a place changed meanwhile waits for it rather than running on
    /// the flags it cleared.
    private var asking: Task<Void, Never>?
    /// The suite the roles were last asked under -- `.some(nil)` plain, as
    /// the config resolves them -- and `nil` before the first read: a session
    /// that comes to run under another suite has them read again (GUI 6b).
    private var rolesSuite: String??
    /// Which roles read is the latest: an earlier one landing after it is
    /// let go.
    private var rolesAsked = 0
    /// The inspector appeared while the library had no binary -- before the
    /// launch's discovery answered, or with nothing installed -- so its one
    /// read read nothing: it is made once a binary is the library's (GUI 6b).
    private var inspectorOwed = false
    /// Each running compaction's job, by its chat's id, for its Stop.
    private var compactJobs: [String: any JobRunning] = [:]
    /// The model the next new session starts on, once.
    private var nextModel: String?
    /// The suite the next new session starts under, once, and whether forced
    /// past the CLI's memory refusal.
    private var nextSuite: (name: String, force: Bool)?
    /// The suite a switch to a new chat was asked under, with the question it
    /// waited on: the dialog's closing clears `nextSuite` with the question
    /// (`dismissPending()`) before its yes runs, so the yes takes the suite
    /// back from here (GUI M20).
    private var suiteAsked: (question: Pending, suite: (name: String, force: Bool))?
    private var inView = false
    /// The open session leaves view mid-turn: pause it when the turn ends.
    private var pauseWhenIdle = false
    /// A rename of the open session that waits for its turn to end, on a
    /// binary that would put its own title back (`keepsOutsideRenames`).
    private var renameWhenIdle: (chat: ChatSummary, name: String)?
    /// The ids listed when a new session opened -- read afresh once the
    /// session before it had closed -- for a binary that names no chat: the
    /// one it is saved as is the one that appears. `nil` when nothing is to
    /// be guessed: a chat reopened, one the session names, a `--private` one.
    private var listedBeforeNew: Set<String>?
    /// The model the open session's meter window was last asked for: the one
    /// its `session` event named, then each one a `result` said answered.
    private var windowModel: String?
    /// The symphonies an execute session's `/play` offers.
    private var plays: [PlayChoice] = []
    /// What the quit's wait is measured on.
    private let clock: any Clock<Duration>
    /// The passed-over override has been said: it is said once a launch.
    private var saidSkippedOverride = false
    /// The window closed or the app is quitting: no child starts again until
    /// `start(inView:)` opens the place once more.
    private var shut = false
    /// The open session's close has run to its end -- its child gone, any
    /// delete it promised done -- so a quit has nothing left to wait for.
    private var closed = false
    /// Every promised delete begun, by the chat it deletes: a later ask --
    /// a second close of the session, the quit's -- joins the first, so
    /// `chats delete` runs once per chat. Each answers its failure, if any.
    private var deletions: [String: Task<String?, Never>] = [:]

    /// The library; `jobs` runs its long acts -- a saved chat's compaction --
    /// and `clock` is what a quit's wait on a child is measured on.
    public init(
        starter: any ChatStarting, runner: any CommandRunning, preferences: Preferences, jobs: any JobStarting,
        now: @escaping () -> Date = Date.init, clock: any Clock<Duration> = ContinuousClock()
    ) {
        self.starter = starter
        self.runner = runner
        self.jobs = jobs
        self.preferences = preferences
        self.now = now
        self.clock = clock
        inspectorOpen = preferences.inspectorOpen
        inspectorWidth = preferences.inspectorWidth
        current = SessionViewModel(starter: starter, launch: ChatLaunch(), reader: runner)
    }

    /// The library, its long acts run on the app's own jobs core -- real
    /// processes, listed in the app's registry.
    public convenience init(
        starter: any ChatStarting, runner: any CommandRunning, preferences: Preferences,
        now: @escaping () -> Date = Date.init, clock: any Clock<Duration> = ContinuousClock()
    ) {
        self.init(starter: starter, runner: runner, preferences: preferences, jobs: JobStarter(), now: now, clock: clock)
    }

    // MARK: - The place

    /// The app started, or its window opened again: find the binary, read
    /// the list, and -- when Sessions is in view -- open the session left open
    /// last time, else a new one; an inspector that appeared before the
    /// binary was found has its reads made then. Ordered after the shutdown
    /// in flight: a window closed and opened again within the grace starts
    /// nothing until the child before it has gone.
    public func start(inView: Bool) async {
        await closeCurrent()
        shut = false
        self.inView = inView
        listing = .reading
        let outcome = await starter.locateBinary()
        switch outcome {
        case .notFound, .unreachable:
            // Nothing found now is nothing held: a binary found before -- on
            // the connection used before (GUI 7a) -- is never run in its place.
            found = nil
            listing = .missing
            await replace(with: .new, starter: starter)
            return
        case .found(let found, _):
            self.found = found
            skippedOverride = outcome.skippedOverride.map { ($0.candidate.url.path, $0.reason) }
            sayOnce(outcome)
        }
        // What the binary can do, known before any session starts or any
        // other place reads (GUI 4k).
        await learnCapabilities()
        await refresh()
        await readModels()
        let last = preferences.openChat.flatMap { id in chats.contains { $0.id == id } ? id : nil }
        await replace(with: last.map(Target.chat) ?? .new, starter: located)
        await readOwedInspector()
    }

    /// Sessions came into view: resume the open session, read the list again
    /// -- with the window closed, nothing starts until it opens again.
    public func cameIntoView() async {
        inView = true
        pauseWhenIdle = false
        if !shut {
            if current.isPaused {
                current.resume()
            } else if current.connection == .idle {
                current.start()
            }
        }
        await refresh()
    }

    /// Another place took the window: pause the open session now if it is
    /// idle, else once its turn ends. A conversation nothing of which is
    /// written is never paused -- no `--resume` could carry it on, and the
    /// CLI refuses `--private` with one -- so it stays the one live child
    /// until it is closed. One already closing -- a switch, a delete -- is
    /// passed over: it has nothing to pause, and the next place's reads never
    /// wait on its child's exit (a pause would wait for it, GUI 6a); the
    /// session the switch opens starts only once Sessions is back in view.
    public func leftView() async {
        inView = false
        guard !current.isShutDown, !current.isLostIfEnded else { return }
        if busy {
            pauseWhenIdle = true
        } else {
            await current.pause()
        }
    }

    /// A turn is running in the open session, or stopping.
    private var busy: Bool {
        if case .stopping = current.transcript.status { return true }
        return current.transcript.turnInFlight
    }

    /// The window closed: the open session ends (and a private one on the
    /// fallback is deleted), and nothing starts again until the window opens.
    public func shutDown() async {
        shut = true
        await closeCurrent()
    }

    /// Whether quitting must wait: the open session holds a child or is
    /// launching one, or a delete its private fallback promised has not run.
    public var needsShutdown: Bool {
        !closed && (current.isLive || current.privateMode == .deletedOnClose)
    }

    /// ⌘Q: nothing starts again; the open session is ended -- a launch still
    /// locating called off, its child asked to go and terminated if it will
    /// not -- then the delete its private fallback promised runs. The child is
    /// waited for at most the session's grace, on the library's clock: one
    /// that will not end by then is given up, so the app still quits -- but
    /// only once its stop's SIGTERM has been sent, now rather than at the
    /// stop's own deadline just after (GUI 6a), and the promised delete runs
    /// only after that signal. A close already in flight -- a switch's, the
    /// window's -- is joined, never repeated.
    public func quit() async -> ShutdownReport {
        shut = true
        let session = current
        let ended = await finishes(within: SessionViewModel.grace) { await session.shutDown() }
        if !ended { await session.terminateNow() }
        let failure = await deletePromised(of: session)
        if session === current { closed = true }
        let deleted = session.privateMode == .deletedOnClose && session.savedChatID != nil && failure == nil
        return ShutdownReport(ended: ended, deleteFailure: failure, deletedWhileEnding: !ended && deleted)
    }

    /// Waits for `work` at most `limit` on the library's clock: whether it
    /// finished in time. Given up, the work carries on.
    private func finishes(within limit: Duration, _ work: @escaping @MainActor @Sendable () async -> Void) async -> Bool {
        let first = FirstAnswer()
        let clock = self.clock
        return await withCheckedContinuation { continuation in
            first.continuation = continuation
            let timer = Task { @MainActor in
                try? await clock.sleep(for: limit)
                first.give(false)
            }
            Task { @MainActor in
                await work()
                timer.cancel()
                first.give(true)
            }
        }
    }

    // MARK: - What the binary can do

    /// Asks the binary found what it speaks -- `apogee __machine-schema`, run
    /// as a command (it takes no `--output-format`), which answers with no
    /// config and no backend -- and sets every capability flag from it before
    /// any session starts (GUI 4k): whatever place a launch restores, no
    /// screen runs on a fallback against a capable binary. What was known of
    /// an earlier binary goes first, so a binary that doesn't answer leaves
    /// them unknown -- the fallback, never asserted -- until a session says
    /// (its `session` event, the refresh). The ask is held while it runs,
    /// so a `checkBinary` made meanwhile waits for its answer (GUI 6b).
    private func learnCapabilities() async {
        guard let found else { return }
        let ask = Task { await self.ask(found) }
        asking = ask
        await ask.value
        if asking == ask { asking = nil }
    }

    private func ask(_ found: FoundBinary) async {
        lastAccepts = nil
        lastEvents = nil
        lastSchema = nil
        askedOf = fingerprint(found.url)
        guard case .done(let text) = await runner.command(binary: found.url, ["__machine-schema"]),
            let schema = MachineSchema(text: text)
        else { return }
        lastAccepts = schema.accepts
        lastEvents = schema.events
        lastSchema = schema.schema
    }

    /// Asks the binary again when its file changed since it was asked --
    /// another build installed where it stood -- so a place never runs on
    /// what the earlier build could do. Otherwise nothing runs: the file's
    /// attributes are compared. An ask already in flight is waited for
    /// first, never passed by: its file was the one compared, so returning
    /// at once would let a place run on the flags it cleared (GUI 6b).
    public func checkBinary() async {
        if let asking { await asking.value }
        guard let found, fingerprint(found.url) != askedOf else { return }
        await learnCapabilities()
    }

    /// A binary a session's own locate found -- Try again, after nothing was
    /// found at launch -- while the library had none, or another, made the
    /// library's (`found`, set as the session found it) and taken up as the
    /// launch takes one (GUI 6b): its capabilities asked, the list and the
    /// models read -- and the inspector's reads, which found no binary when
    /// it appeared -- then handed up, so every place has it. A session that
    /// is to be known by the chat that appears is measured against the list
    /// read now: its child has written nothing yet.
    private func adopted(_ binary: FoundBinary, for session: SessionViewModel) async {
        await learnCapabilities()
        await refresh()
        if session === current, listedBeforeNew == nil, listing == .read, session.chatID == nil,
            session.privateMode != .nothingWritten, !session.hasTurns
        {
            listedBeforeNew = Set(chats.map(\.id))
        }
        await readModels()
        await readOwedInspector()
        await binaryAdopted?(binary.url)
    }

    /// Whether the binary has said what it can do -- its vocabulary, or a
    /// session's announcement. Until it has, every flag is the fallback and
    /// no screen asserts what it cannot do.
    public var capabilitiesKnown: Bool { lastSchema != nil }

    // MARK: - Reading

    /// Reads `chats list` again; and, when its rows name backends (the CLI's
    /// 52a), `models list` for each backend's kind.
    public func refresh() async {
        guard let found else { return }
        if listing != .read { listing = .reading }
        let outcome = await runner.read(binary: found.url, ["chats", "list"])
        guard let document = outcome.document else {
            listing = .failed(outcome.failure ?? "the list could not be read")
            return
        }
        chats = ChatSummary.list(from: document)
        listing = .read
        identifyNewSession(closed: false)
        if chats.contains(where: { $0.backend != nil }) && !modelsRead {
            await readModels()
        }
    }

    /// Reads `models list` once: each backend's kind (the glyphs) and the
    /// configured backends a chat runs on (the settings sheet's choices and
    /// the execute door's) -- never stored weights, nor an `mlx` entry over a
    /// kind that answers no chat (`ModelRow.chatBackends`, the GUI's M4).
    private func readModels() async {
        guard let found, let models = await runner.read(binary: found.url, ["models", "list"]).document else { return }
        modelsRead = true
        kinds = ModelKind.byBackend(from: models)
        // On a server a vendor CLI's entry is never offered to chat: the
        // server refuses it by name (GUI 7c); it stays listed in Models.
        let rows = ModelRow.list(from: models)
        backends = ModelRow.chatBackends(rows, onServer: Reach(binary: found.url).onServer)
        baseModels = ModelRow.baseBackends(rows)
        notServed = Reach(binary: found.url).onServer ? rows.filter(\.isVendorCLI).map(\.backend) : []
        current.modelChoices = backends
        current.baseModelChoices = baseModels
    }

    /// The window of the model a session runs on, for its meter: `models
    /// info <model>` -- a stored set's typed `data.window.tokens` (the CLI's
    /// 52e), else the leading count of its `window` field ("8192 tokens (the
    /// default)"). An API model states none: unknown, never guessed.
    ///
    /// The model is the one the `session` event named, then each one a
    /// `result` says answered (GUI M10): neither `result` nor its `usage`
    /// carries a window, so it is read as the opening model's is. A read
    /// that lands once an answer has named another model is let go; one for
    /// a model that `replaces` another that fails leaves the meter unknown,
    /// since the last model's window is not this one's.
    private func readWindow(of model: String, for session: SessionViewModel, replaces: Bool = false) async {
        guard let found else { return }
        let info = await runner.read(binary: found.url, Argv.line(["models", "info"], names: [model])).document
        guard session.transcript.model == model else { return }
        if let info {
            session.contextWindow = Self.window(in: info)
        } else if replaces {
            session.contextWindow = nil
        }
    }

    static func window(in info: ReadDocument) -> Int? {
        if let tokens = info.value["data"]?["window"]?["tokens"]?.intValue, tokens > 0 { return tokens }
        guard let text = Field.list(from: info).first(where: { $0.label == "window" })?.value else { return nil }
        let digits = text.prefix { $0.isNumber }
        return Int(digits).flatMap { $0 > 0 ? $0 : nil }
    }

    /// Reads the roles for the inspector, as the open session resolves them
    /// (GUI 6b): `models status --suite <name>` under the suite it runs
    /// under -- `--suite off` for none -- the CLI's word where its `session`
    /// event says it, else its launch's flag; plain `models status`, the
    /// config's default suite, only where neither says. The `suite` and
    /// `footprint` fields are left out: the Suite line says the suite, and
    /// neither is a role. A read that fails clears what an earlier one read
    /// -- perhaps under the suite the session left -- so the inspector shows
    /// the failure alone, as recall's does.
    public func refreshRoles() async {
        guard let found else { return }
        let suite = current.runningSuite
        rolesSuite = .some(suite)
        rolesAsked += 1
        let asked = rolesAsked
        let outcome = await runner.read(binary: found.url, Argv.line(["models", "status"], options: suite.map { [.value("--suite", $0)] } ?? []))
        // A read for a suite the session has since left is let go.
        guard asked == rolesAsked else { return }
        if let document = outcome.document {
            roles = Field.list(from: document).filter { !Self.notRoles.contains($0.label) }
            rolesFailure = nil
        } else {
            roles = []
            rolesFailure = outcome.failure
        }
    }

    /// The inspector's reads as it appears: the roles, then what recall
    /// holds -- once a vocabulary ask in flight has answered, so recall is
    /// never passed over on flags the ask cleared. With no binary yet --
    /// the launch's discovery still running, or nothing installed -- they
    /// are owed instead, and made once a binary is the library's: the
    /// launch's, or the one a session's Try again found (GUI 6b).
    public func refreshInspector() async {
        if let asking { await asking.value }
        guard found != nil else {
            inspectorOwed = true
            return
        }
        inspectorOwed = false
        await refreshRoles()
        await refreshRecall()
    }

    /// The inspector's reads, if it appeared with no binary to read with.
    private func readOwedInspector() async {
        guard inspectorOwed else { return }
        await refreshInspector()
    }

    /// The fields `models status` writes beside the roles under a suite:
    /// the suite's name and its footprint.
    static let notRoles: Set<String> = ["suite", "footprint"]

    /// The roles read again when the open session has come to run under
    /// another suite than they were read under -- `/suite`, the header, a
    /// `session` event naming its own, another session opened. Unread, they
    /// wait for the inspector.
    private func rolesFollowSuite() {
        guard let read = rolesSuite, read != current.runningSuite else { return }
        Task { await refreshRoles() }
    }

    /// Which saved conversation the open session is, as the list just read
    /// says.
    ///
    /// A session that names its chat (`chat_id`, the CLI's M28) is that chat
    /// from its `session` event on; the list only says when it is written --
    /// once a turn of it is answered -- so a relaunch, Rename and Delete can
    /// act on it. Nothing is guessed for it.
    ///
    /// A binary before M28 names none, and saves a new session under an id
    /// the app did not choose: the one id that appeared since it opened --
    /// against the list read afresh once the session before it had closed
    /// (`replace`) -- whose turns are the turns the session has had answered
    /// (GUI 6a). Nothing is guessed before its own turn is answered: a chat
    /// written elsewhere meanwhile -- a terminal's `apogee chat` -- would be
    /// taken, renamed, resumed and, for the private fallback, deleted as its
    /// own. One that appears while the session has sent nothing is counted
    /// among those listed before, so it is never a candidate later. Two at
    /// once (another session saved meanwhile) name none, rather than guess.
    /// `closed`: the session's child has gone, so its own chat is saved --
    /// an unsent one empty, as an older binary saves it on closing -- and is
    /// guessed whatever it has answered: a closing private session's own,
    /// whose promised delete must find it.
    private func identifyNewSession(closed: Bool) {
        if let named = current.chatID {
            if !current.isSaved, chats.contains(where: { $0.id == named }) { current.identify(named) }
            return
        }
        guard current.privateMode != .nothingWritten, let before = listedBeforeNew else { return }
        let answered = current.transcript.answeredTurns
        guard closed || answered > 0 else {
            // Unsent and not closing, its own chat not written yet: whatever
            // appears now is someone else's. Once it is shut down, the chat
            // that appears may be the one its close saved, which `closed`
            // then finds.
            if !current.hasTurns && !current.isShutDown { listedBeforeNew = before.union(chats.map(\.id)) }
            return
        }
        let appeared = chats.filter { !before.contains($0.id) && $0.turns == answered }.map(\.id)
        if appeared.count == 1, let id = appeared.first {
            current.identify(id)
            listedBeforeNew = nil
            if current.privateMode == nil {
                preferences.openChat = id
            }
        }
    }

    // MARK: - Opening

    /// Opens a saved conversation, or a new one. A private conversation that
    /// can't be reopened asks first, and so does a turn running in the open
    /// session.
    public func open(_ target: Target) async {
        if case .chat(let id) = target, current.chatID == id { return }
        if current.isLostIfEnded {
            askToSwitch(.endPrivate(for: target))
            return
        }
        if current.transcript.turnInFlight {
            askToSwitch(.stopTurn(for: target))
            return
        }
        await switchTo(target)
    }

    /// ⌘N.
    public func newSession() async {
        await open(.new)
    }

    /// A new session on `model` -- `-m` -- from the models library's "Use in
    /// a new session".
    public func newSession(on model: String) async {
        nextModel = model
        await open(.new)
    }

    /// A new chat under `suite` -- `chat --suite <name>`, and `--force` where
    /// the person forced one the CLI prices over this machine's memory --
    /// from the Suites place's Open a chat under it (GUI 4i).
    public func newSession(under suite: String, force: Bool = false) async {
        nextSuite = (suite, force)
        await open(.new)
    }

    /// Whether the open session can be moved to another suite: one there --
    /// live, launching or paused -- that a relaunch can carry on.
    public var canSwitchSuite: Bool {
        guard !shut, current.canSwitchSuite else { return false }
        return current.isLive || current.isPaused || current.transcript.status == .ended
    }

    /// The open session moved under `suite` -- `off` for none -- as `/suite`
    /// moves it: a relaunch with `--resume` and `--suite`, said in its
    /// transcript (`SessionViewModel.switchSuite`).
    public func switchSuite(to suite: String, force: Bool = false) async {
        guard canSwitchSuite else { return }
        await current.switchSuite(to: suite, force: force)
    }

    /// The suite chooser for the open session (`/suite`, its header, the new
    /// state's Choose a suite): the suites and the default read, and the
    /// CLI's verdict on each -- `models status --suite <name>` -- then shown.
    public func chooseSuite() async {
        let session = current
        await readSuiteChoices(for: session)
        guard session === current else { return }
        session.presenting = .suites
    }

    /// `config get suites` and the default, then each suite's footprint as
    /// the CLI prices it, handed to `session` for its chooser.
    private func readSuiteChoices(for session: SessionViewModel) async {
        await readSuites()
        guard let found else { return }
        var choices: [SuiteChoice] = []
        for name in suites {
            let read = await runner.read(binary: found.url, Argv.line(["models", "status"], options: [.value("--suite", name)]))
            choices.append(SuiteChoice(
                name: name, footprint: read.document.flatMap(SuiteFootprint.init(document:)), isDefault: name == defaultSuite))
        }
        session.suiteChoices = choices
        session.defaultSuite = defaultSuite
    }

    /// Whether the build streams a long job's events (52b), as its vocabulary
    /// says -- read at launch, refreshed by each session's announcement;
    /// `false` until it has said -- the fallback.
    public var streamsJobs: Bool { lastEvents?.contains("job") ?? false }

    /// Whether the build carries the CLI's whole track 52 (schema 2026-10-20
    /// or later): a new brief planned alone (52c's dry run) among it.
    public var hasTrack52: Bool { (lastSchema ?? "") >= "2026-10-20" }

    /// The build's vocabulary date, as `__machine-schema` said it at launch
    /// and the last session refreshed it; `nil` until the binary has said --
    /// for a place that decides by a date of its own (Training's, GUI M14).
    public var vocabulary: String? { lastSchema }

    /// Whether a running session keeps a rename made from outside -- `chats
    /// title` beside it -- rather than putting its own title back on its next
    /// save (the CLI's 55b), as the last session's vocabulary says: 2026-10-25
    /// or later. 55b shipped before the schema moved to that date (55h's
    /// change), so every build announcing it keeps outside renames; one built
    /// between the two announces 2026-10-24 and is taken as older -- the side
    /// that still renames correctly, at the cost of a pause.
    public var keepsOutsideRenames: Bool { (lastSchema ?? "") >= "2026-10-25" }

    /// The found binary's version, as `apogee version` said it.
    public var binaryVersion: String? { found?.version }

    /// The found binary's whole version line, as `apogee version` printed it:
    /// the Apogee Server window's subtitle (GUI 10b).
    public var binaryVersionLine: String? { found?.versionLine }

    /// The binary the library found, for the other places' reads.
    public var binaryURL: URL? { found?.url }

    /// ⇧⌘N.
    public func newPrivateSession() async {
        await open(.privately)
    }

    /// ⌥⌘N: the execute door, with the suites read for it.
    public func openExecuteDoor() async {
        executeForm = ExecuteForm()
        executeDoorOpen = true
        await readSuites()
    }

    /// `config get suites` and `config get models.default_suite`.
    private func readSuites() async {
        guard let found else { return }
        if case .done(let text) = await runner.command(binary: found.url, ["config", "get", "suites"]) {
            suites = Suite.names(text)
        }
        if case .done(let text) = await runner.command(binary: found.url, ["config", "get", "models.default_suite"]) {
            defaultSuite = text.trimmingCharacters(in: .whitespacesAndNewlines)
        }
    }

    /// The configured backends a chat runs on, as `models list` named them:
    /// the door's models (M4: never an `mlx` entry over a kind that answers
    /// no chat -- its place is the Backends tab, whose details say its kind
    /// in the CLI's words).
    public var modelChoices: [String] { backends }

    /// A door's model as its picker shows it: flagged "(base)" when the
    /// binary states it is a base model (the CLI's APG-28).
    public func modelChoiceLabel(_ backend: String) -> String {
        SessionViewModel.modelChoiceLabel(backend, base: baseModels)
    }

    /// The model a picker may choose on the person's behalf: the first
    /// choice that is no base model -- a base model continues text, so it is
    /// never the chat default (the CLI's APG-28) -- or none, which leaves the
    /// configured default to the CLI.
    public var suggestedModel: String {
        modelChoices.first { !baseModels.contains($0) } ?? ""
    }

    /// Whether the door's session has a suite to orchestrate: one named, or
    /// the default. Bare, the CLI refuses `--orchestrate`.
    public var canOrchestrate: Bool {
        executeForm.suite != nil || !(defaultSuite ?? "").isEmpty
    }

    /// The door's session, as the sheet says it: the catalog read first, for
    /// `/play`; then the one live child, as every opening is.
    public func openExecute() async {
        executeDoorOpen = false
        if let found, let document = await runner.read(binary: found.url, ["symphonies", "list"]).document {
            plays = Symphony.list(from: document).map { PlayChoice(name: $0.name, description: $0.description) }
        }
        await open(.execute(executeForm.launch(orchestrates: canOrchestrate)))
    }

    /// Whether a private session writes nothing (this build has `--private`),
    /// or is deleted when it closes -- known once the build has said what it
    /// reads (`set` arrived with `--private`, 52d).
    public var privateIsNothingWritten: Bool { lastAccepts?.contains("set") ?? false }

    /// ⇧⌘F.
    public func requestSearch() {
        searchRequests += 1
    }

    /// Asks before a switch, keeping the suite a new chat was asked under
    /// with the question, for its yes. Only a question that opens a new chat
    /// takes the suite: a newer one for another chat, asked while it waits,
    /// leaves the suite with the question it was asked with, so that
    /// question's yes still opens under it and the newer one's never carries
    /// it to a later new chat.
    private func askToSwitch(_ question: Pending) {
        pending = question
        switch question {
        case .stopTurn(for: .new), .endPrivate(for: .new): suiteAsked = nextSuite.map { (question, $0) }
        default: break
        }
    }

    /// The person's yes to `answer`, the question the dialog showed: the
    /// switch, the delete, the compaction or the forgetting it asked about.
    /// The dialog's own closing clears `pending` (`dismissPending()`) before
    /// its button's action runs, so the answer is handed in, never read back
    /// (GUI M20); `pending` is cleared only while it is still `answer`, so a
    /// newer question stays to be answered, and a new chat asked under a
    /// suite opens under it.
    public func confirm(_ answer: Pending) async {
        if pending == answer { pending = nil }
        if let asked = suiteAsked, asked.question == answer {
            nextSuite = asked.suite
            suiteAsked = nil
        }
        switch answer {
        case .stopTurn(let target), .endPrivate(let target): await switchTo(target)
        case .delete(let chat): await delete(chat)
        case .compact(let chat): await compact(chat)
        case .forgetRecall: await forgetRecall()
        }
    }

    /// Keeps things as they are: no switch, no delete -- a private
    /// conversation asked about keeps running.
    public func dismissPending() {
        pending = nil
        // A suite asked for a new chat goes with the question it waited on.
        nextSuite = nil
    }

    /// Ends the open session's child -- a turn in it is cancelled the
    /// protocol's way -- then opens `target`: never two children at once.
    private func switchTo(_ target: Target) async {
        await replace(with: target, starter: located)
        await refresh()
    }

    /// Opens `target` in place of the open session. Whatever is open when the
    /// new one is made has been closed first -- its launch called off, its
    /// child gone -- even one another opening made meanwhile, so two openings
    /// at once leave the last one's child alone.
    ///
    /// A new session the binary may not name (one before the CLI's M28) is
    /// later known by the id that appears in the list since it opened, so
    /// what was listed is read afresh once what it replaces has closed --
    /// whatever that saved on closing, an older binary's empty chat for an
    /// unsent session among it, is then listed before, never taken for the
    /// new one -- and never taken from the list as last read (GUI M10). The
    /// read awaits, so it is made inside the loop: an opening made meanwhile
    /// is closed in turn and the list read again, and only then is the next
    /// made, so one child at a time still holds.
    private func replace(with target: Target, starter: any ChatStarting) async {
        var leaving: SessionViewModel
        var listed: Set<String>?
        repeat {
            leaving = current
            await closeCurrent()
            listed = guesses(target) ? await listedNow() : nil
        } while leaving !== current
        make(target, starter: starter, listed: listed)
        if inView && !shut { current.start() }
    }

    /// Whether a session opened as `target` may need its chat guessed: a new
    /// chat, an execute session, or the private fallback that is deleted on
    /// closing -- never a saved chat reopened, or a `--private` one, which
    /// writes nothing.
    private func guesses(_ target: Target) -> Bool {
        switch target {
        case .new, .execute: true
        case .privately: !privateIsNothingWritten
        case .chat: false
        }
    }

    /// The ids `chats list` lists now, read afresh; `nil` when it can't be
    /// read -- no guess is then made, rather than one against a stale list.
    private func listedNow() async -> Set<String>? {
        guard found != nil else { return nil }
        await refresh()
        return listing == .read ? Set(chats.map(\.id)) : nil
    }

    /// The session `target` opens, made the open one; `listed` is what the
    /// list held just before, which a new chat's guess is measured against.
    private func make(_ target: Target, starter: any ChatStarting, listed: Set<String>?) {
        closed = false
        windowModel = nil
        switch target {
        case .new:
            let model = nextModel
            let suite = nextSuite
            nextModel = nil
            nextSuite = nil
            current = SessionViewModel(
                starter: starter,
                launch: ChatLaunch(
                    settings: model.map { RunSettings(model: $0) }, suite: suite?.name, forceSuite: suite?.force ?? false),
                reader: runner)
            current.defaultSuite = defaultSuite
            listedBeforeNew = listed
            preferences.openChat = nil
        case .privately:
            let nothingWritten = privateIsNothingWritten
            current = SessionViewModel(
                starter: starter, launch: ChatLaunch(privately: nothingWritten, noRecall: !nothingWritten),
                reader: runner)
            listedBeforeNew = nothingWritten ? nil : listed
            preferences.openChat = nil
        case .chat(let id):
            current = SessionViewModel(starter: starter, launch: ChatLaunch(resume: id), reader: runner)
            listedBeforeNew = nil
            preferences.openChat = id
        case .execute(let launch):
            current = SessionViewModel(starter: starter, launch: launch, reader: runner)
            current.plays = plays
            current.defaultSuite = defaultSuite
            listedBeforeNew = listed
            preferences.openChat = nil
        }
        current.observer = { [weak self] event in self?.observe(event) }
        // A suite move held over a turn is made once the list read after the
        // turn has said whether it is written (GUI 6a).
        current.movesAfterReadBack = true
        // A session that locates for itself -- none was found at launch --
        // may find a binary while passing the override over: said too. The
        // binary it found is the library's from then on (GUI 6b), so the
        // list, its acts and every other place run on it.
        let session = current
        current.onLocated = { [weak self, weak session] outcome in
            guard let self else { return }
            if let skip = outcome.skippedOverride {
                skippedOverride = (skip.candidate.url.path, skip.reason)
                sayOnce(outcome)
            }
            if case .found(let binary, _) = outcome, binary != found, let session {
                found = binary
                Task { await self.adopted(binary, for: session) }
            }
        }
        current.onAction = { [weak self] action in self?.act(action) }
        current.modelChoices = backends
        current.baseModelChoices = baseModels
    }

    /// Ends the open session's child -- its launch called off, a turn in it
    /// cancelled the protocol's way -- then deletes it, once, if its private
    /// fallback promised so. A second close of the same session joins the
    /// first: its child is stopped once and its delete runs once.
    private func closeCurrent() async {
        let session = current
        await session.shutDown()
        await deletePromised(of: session)
        if session === current { closed = true }
    }

    /// The private fallback's promise, kept once `session`'s child has gone:
    /// its chat deleted -- once the list has named it. Run once per chat; a
    /// second ask joins the first. Returns the failure, in the CLI's words.
    @discardableResult
    private func deletePromised(of session: SessionViewModel) async -> String? {
        guard session.privateMode == .deletedOnClose, let found else { return nil }
        if session.savedChatID == nil {
            await refresh()
            // Closed unsent, an older binary saved it empty: its own still.
            if session === current { identifyNewSession(closed: true) }
        }
        guard let id = session.savedChatID else { return nil }
        if let begun = deletions[id] { return await begun.value }
        let deletion = Task { await delete(privately: id, binary: found.url) }
        deletions[id] = deletion
        return await deletion.value
    }

    private func delete(privately id: String, binary: URL) async -> String? {
        let outcome = await runner.command(binary: binary, Self.deleteArguments(id))
        if let failure = outcome.failure {
            self.failure = "The private session was not deleted: \(failure)"
        }
        await refresh()
        return outcome.failure
    }

    /// An act the open session's window hands up.
    private func act(_ action: SessionAction) {
        switch action {
        case .newSession: Task { await newSession() }
        case .newPrivateSession: Task { await newPrivateSession() }
        case .rename: renaming = currentChat
        case .delete: if let chat = currentChat { askToDelete(chat) }
        case .toggleInspector: inspectorOpen.toggle()
        case .openChat(let id): Task { await open(.chat(id)) }
        case .chooseSuite: Task { await chooseSuite() }
        }
    }

    /// Discovery as run once, for the sessions after it: what it passed over
    /// is the library's to say (`skippedOverride`), so the sessions' own
    /// outcome lists nothing passed over.
    private var located: any ChatStarting {
        found.map { LocatedStarter(base: starter, found: $0) } ?? starter
    }

    /// Says, the first time this launch's discovery passes the override
    /// over, which binary runs instead and why the override was not used.
    private func sayOnce(_ outcome: DiscoveryOutcome) {
        guard !saidSkippedOverride, case .found(let found, _) = outcome, let skip = outcome.skippedOverride else { return }
        saidSkippedOverride = true
        say?("Not using \(skip.candidate.url.path): \(skip.reason) -- running \(found.url.path) instead")
    }

    private func observe(_ event: SessionEvent) {
        guard case .event(let event) = event else {
            // The child ended before its turn did: a rename that waited for
            // the turn is made now, its child gone, by `chats title` alone.
            if let waiting = renameWhenIdle {
                renameWhenIdle = nil
                Task { await rename(waiting.chat, to: waiting.name) }
            }
            return
        }
        switch event.kind {
        case .session(let info):
            lastAccepts = info.capabilities?.accepts ?? []
            lastEvents = info.capabilities?.events ?? []
            lastSchema = info.capabilities?.schema
            rolesFollowSuite()
            let session = current
            if let id = info.chatID, session.chatID == id, session.privateMode == nil {
                // The session names its chat (the CLI's M28): it is that
                // one, at once -- no guess is made for it, and a relaunch
                // reopens it once a turn has written it (`start` reopens a
                // listed chat only).
                listedBeforeNew = nil
                preferences.openChat = id
            }
            windowModel = info.model
            Task { await readWindow(of: info.model, for: session) }
        case .result:
            // An answer naming another model than the meter's: that model's
            // window, read as the opening one's was (GUI M10). Until then
            // the meter keeps the last model's, as the header does.
            let session = current
            if let answered = session.transcript.model, answered != windowModel {
                let replaces = windowModel != nil
                windowModel = answered
                Task { await readWindow(of: answered, for: session, replaces: replaces) }
            }
            turnEnded()
        case .error:
            turnEnded()
        default:
            break
        }
    }

    /// A turn ended: what it changed is read back, a suite move held over it
    /// made -- carried on or not as the list just read says (GUI 6a) -- a
    /// rename that waited for it is made, and a session out of view is paused
    /// now it is idle.
    private func turnEnded() {
        let session = current
        Task {
            await refresh()
            if session === current { await session.runHeldMove() }
            if let waiting = renameWhenIdle {
                renameWhenIdle = nil
                await rename(waiting.chat, to: waiting.name)
            }
            if pauseWhenIdle && !inView {
                pauseWhenIdle = false
                await current.pause()
            }
        }
    }

    // MARK: - Changing

    /// Renames a saved conversation: `chats title <id> -- <name>`, read back --
    /// the name after `--`, so the binary never reads it as a flag (`Argv`).
    ///
    /// The open session's own conversation, while its child runs, is renamed
    /// so that its next turn keeps the name: in place on a binary that keeps
    /// outside renames (the CLI's 55b); on an older one, whose running session
    /// would save its own title back over it, the session is paused first and
    /// resumed after -- an ordinary chat resumes by its id -- and mid-turn the
    /// rename waits for the turn to end.
    public func rename(_ chat: ChatSummary, to name: String) async {
        let name = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let found, !name.isEmpty, name != chat.name else { return }
        let session = current
        let pauses = chat.id == session.chatID && session.isLive && !keepsOutsideRenames
        if pauses && busy {
            renameWhenIdle = (chat, name)
            say?("Renaming when this turn ends")
            return
        }
        if pauses { await session.pause() }
        let outcome = await runner.command(binary: found.url, Self.titleArguments(chat.id, name))
        if pauses && session === current && inView && !shut { session.resume() }
        await refresh()
        if let failure = outcome.failure {
            self.failure = failure
            say?("Not renamed: \(failure)")
        } else {
            failure = nil
            say?("Renamed to \(name)")
        }
    }

    /// Asks before deleting.
    public func askToDelete(_ chat: ChatSummary) {
        pending = .delete(chat)
    }

    /// `chats delete <id>`, read back. The open session, if it is the one,
    /// ends first and a new one opens in its place.
    private func delete(_ chat: ChatSummary) async {
        guard let found else { return }
        if current.chatID == chat.id {
            await replace(with: .new, starter: located)
        }
        let outcome = await runner.command(binary: found.url, Self.deleteArguments(chat.id))
        await refresh()
        if let failure = outcome.failure {
            self.failure = failure
            say?("Not deleted: \(failure)")
        } else {
            failure = nil
            say?("Deleted \(chat.name)")
        }
    }

    public func dismissFailure() {
        failure = nil
    }

    // MARK: - A saved conversation's details, compaction, recall (GUI 4k)

    /// Whether the binary is asked for the documents the CLI's M31 gave its
    /// prose reads -- `chats info`, `chats recall` -- first: its vocabulary,
    /// read at launch and refreshed by each session, dated 2026-10-26 or
    /// later (GUI M15). A refusal of the flag falls back to the text whatever
    /// the date.
    public var readsDocuments: Bool { ProseReads.asksDocuments(vocabulary: lastSchema) }

    /// `chats info <id>` -- the details the CLI states of a saved
    /// conversation: when it started and changed, its turns and messages, how
    /// often it was compacted -- for its sheet: its `chat.info` document,
    /// typed, on a binary that has it (the CLI's M31), else the text it
    /// prints, run as a command and read a `label: value` a line.
    public func showInfo(_ chat: ChatSummary) async {
        guard let found else { return }
        switch await runner.documentOrText(binary: found.url, Self.infoArguments(chat.id), asksDocument: readsDocuments, ChatDetails.init(document:)) {
        case .document(let details):
            info = ChatInfo(chat: chat, fields: details.fields, failure: nil, details: details)
        case .text(let text):
            info = ChatInfo(chat: chat, fields: Field.lines(text), failure: nil, details: nil)
        case .failed(let why):
            info = ChatInfo(chat: chat, fields: [], failure: why, details: nil)
        }
    }

    /// Whether `chat` can be compacted from here: on a binary with the CLI's
    /// 52d (`chats compact`), not while a compaction of it runs, and -- the
    /// open session's own conversation, its child running -- by a session
    /// that takes the `compact` line, so the CLI never rewrites a file the
    /// running session saves over.
    public func canCompact(_ chat: ChatSummary) -> Bool {
        guard hasTrack52, !isCompacting(chat) else { return false }
        return compactsInSession(chat) ? current.canCompact : true
    }

    /// Whether a compaction of `chat` runs now, as a job: its row is busy.
    public func isCompacting(_ chat: ChatSummary) -> Bool {
        compactions[chat.id] != nil
    }

    /// Stops `chat`'s compaction as its job is stopped -- an interrupt, then
    /// termination if it will not go. The CLI saves a compaction only once
    /// it has finished.
    public func stopCompacting(_ chat: ChatSummary) async {
        await compactJobs[chat.id]?.stop(grace: .seconds(10))
    }

    /// Asks before compacting: it rewrites the saved history as a summary.
    public func askToCompact(_ chat: ChatSummary) {
        guard canCompact(chat) else { return }
        pending = .compact(chat)
    }

    /// The open session's conversation while its child runs: compacted by
    /// that session, never under it.
    private func compactsInSession(_ chat: ChatSummary) -> Bool {
        chat.id == current.chatID && current.isLive
    }

    /// Compacts `chat` once the person said yes: in its own session when it
    /// is the one running (the session's `compact` line, held while a turn
    /// runs), else `chats compact <id> --yes` -- the CLI asks nothing on a
    /// pipe without `--yes`, and refuses -- read back, its own words said.
    ///
    /// A saved chat's compaction is a model turn over its whole history, so
    /// it runs as a supervised job (GUI 6b): no read's timeout ends it, it is
    /// listed for the monitor and stopped by quit, its row is busy until it
    /// ends, and Stop interrupts it. Returns once it has.
    private func compact(_ chat: ChatSummary) async {
        guard let found else { return }
        if compactsInSession(chat) {
            current.compact()
            say?("Compacting \(chat.name) in its session")
            return
        }
        guard compactJobs[chat.id] == nil else { return }
        let job = jobs.startJob(binary: found.url, arguments: Self.compactArguments(chat.id), streaming: false)
        compactJobs[chat.id] = job
        compactions[chat.id] = JobProgress()
        for await update in job.updates { compactions[chat.id]?.apply(update) }
        compactJobs[chat.id] = nil
        let progress = compactions.removeValue(forKey: chat.id)
        await refresh()
        if info?.chat.id == chat.id { await showInfo(chat) }
        switch progress?.status {
        case .done?:
            failure = nil
            say?(progress?.lastSaid.flatMap(Self.lastLine) ?? "Compacted \(chat.name)")
        case .failed(let why)?:
            failure = why
            say?("Not compacted: \(why)")
        case .stopped?:
            say?("Not compacted: stopped")
        case .running?, nil:
            // Its updates ended with no word of how it ended.
            say?("Not compacted: it ended without saying how")
        }
    }

    /// `chats recall` -- what recall holds -- on a binary with the CLI's 52e;
    /// nothing on one without. On a binary that lists the summaries (the
    /// CLI's M31) its document: each summary, and the count line said from
    /// it; else the count line the text prints. A read that fails clears what
    /// an earlier one listed -- the count line, the summaries, the one
    /// chosen -- so the inspector shows the failure alone, and Forget never
    /// names, or is held off by, summaries no read just saw (GUI 6b), as
    /// Settings has it.
    public func refreshRecall() async {
        guard let found, hasTrack52 else {
            recall = nil
            recallFailure = nil
            recallListing = nil
            recallSelection = nil
            return
        }
        switch await runner.documentOrText(binary: found.url, ["chats", "recall"], asksDocument: readsDocuments, RecallListing.init(document:)) {
        case .document(let listing):
            recallListing = listing
            recall = listing.countLine
            recallFailure = nil
        case .text(let text):
            recallListing = nil
            recall = RecallListing.countLine(in: text)
            recallFailure = nil
        case .failed(let why):
            recallListing = nil
            recall = nil
            recallSelection = nil
            recallFailure = why
        }
        if let chosen = recallSelection, recallListing?.summaries.contains(where: { $0.chat == chosen }) != true {
            recallSelection = nil
        }
    }

    /// Shows one summary's text in the inspector -- `nil`, none -- chosen by
    /// its chat.
    public func selectRecall(_ chat: String?) {
        recallSelection = chat
    }

    /// Whether Forget has anything to erase: on a binary that lists the
    /// summaries, only while it lists some (or some are due one) -- the CLI
    /// says "nothing to forget" otherwise; on an older one, whenever recall
    /// is there to ask about.
    public var canForgetRecall: Bool {
        guard hasTrack52 else { return false }
        return recallListing?.holdsAny ?? true
    }

    /// Asks before forgetting: what recall holds is read first, so it is
    /// seen before it goes -- and, where the listing says it holds nothing,
    /// nothing is asked.
    public func askToForgetRecall() async {
        guard hasTrack52 else { return }
        await refreshRecall()
        guard canForgetRecall else { return }
        pending = .forgetRecall
    }

    /// Forget's question: how many summaries go and which, named, where the
    /// binary lists them (GUI M15); the count line where it doesn't; that
    /// recall could not be read, where the read just failed (GUI 6b) -- in
    /// the words Settings asks it in.
    public var forgetRecallMessage: String {
        RecallListing.forgetQuestion(listing: recallListing, countLine: recall, unread: recallFailure)
    }

    /// `chats recall --forget --yes` once the person said yes -- every
    /// chat's summary gone, every transcript kept -- read back, the CLI's own
    /// words said.
    private func forgetRecall() async {
        guard let found, hasTrack52 else { return }
        let outcome = await runner.command(binary: found.url, ["chats", "recall", "--forget", "--yes"])
        await refreshRecall()
        if let failure = outcome.failure {
            self.failure = failure
            say?("Not forgotten: \(failure)")
        } else if case .done(let stdout) = outcome {
            failure = nil
            say?(Self.lastLine(stdout) ?? "Recall forgotten")
        }
    }

    /// The last line a command printed, trimmed; `nil` for none.
    static func lastLine(_ text: String) -> String? {
        text.split(whereSeparator: \.isNewline).last.map { $0.trimmingCharacters(in: .whitespaces) }
    }

    // MARK: - What the list shows

    /// The list, filtered and grouped by date, newest first.
    public var groups: [ChatGroup] {
        let needle = query.trimmingCharacters(in: .whitespaces).lowercased()
        // A private session on the fallback is saved until it closes: never listed.
        let listed = current.privateMode == nil ? chats : chats.filter { $0.id != current.chatID }
        let shown = needle.isEmpty ? listed : listed.filter { $0.name.lowercased().contains(needle) }
        return ChatGroup.grouping(shown, now: now())
    }

    /// What the list says when it has no rows to show.
    public var emptyText: String? {
        switch listing {
        case .notRead, .reading: return nil
        case .missing: return "Apogee isn't installed, so there are no sessions to list."
        case .failed(let message): return "The sessions could not be read: \(message)"
        case .read: break
        }
        if chats.isEmpty { return "No saved sessions yet. Each one is listed here after its first turn." }
        if groups.isEmpty { return "No sessions match “\(query)”." }
        return nil
    }

    /// The kind of model a saved conversation runs on, when its row names its
    /// backend and that backend's kind is known; `nil` draws the one neutral
    /// glyph (the design's G8 fallback).
    public func kind(of chat: ChatSummary) -> ModelKind? {
        chat.backend.flatMap { kinds[$0] }
    }

    /// When a row was last changed, as the list shows it: the time today or
    /// yesterday, the weekday within the week, the date before that.
    public func when(_ chat: ChatSummary, calendar: Calendar = .current) -> String {
        guard let updated = chat.updated else { return "" }
        let days = calendar.dateComponents(
            [.day], from: calendar.startOfDay(for: updated), to: calendar.startOfDay(for: now())
        ).day ?? .max
        var style = Date.FormatStyle(timeZone: calendar.timeZone)
        style.calendar = calendar
        switch days {
        case ...1: return updated.formatted(style.hour().minute())
        case 2...7: return updated.formatted(style.weekday(.abbreviated))
        default: return updated.formatted(style.month(.abbreviated).day())
        }
    }

    /// Whether `chat` is the open session.
    public func isOpen(_ chat: ChatSummary) -> Bool {
        current.chatID == chat.id
    }

    /// The open session's saved row, once it has one.
    public var currentChat: ChatSummary? {
        current.chatID.flatMap { id in chats.first { $0.id == id } }
    }

    // MARK: - The inspector

    /// The inspector's sections, from what the session said and the reads.
    public var inspector: Inspector {
        Inspector(
            chat: currentChat, chatID: current.savedChatID, model: current.transcript.model,
            kind: currentChat.flatMap(kind(of:)), lastTurn: lastUsage, roles: roles,
            rolesFailure: rolesFailure, recall: hasTrack52 ? recall : nil, recallFailure: hasTrack52 ? recallFailure : nil,
            recallSummaries: hasTrack52 ? recallListing?.summaries : nil,
            recallSelected: hasTrack52 ? recallSelection.flatMap { chat in recallListing?.summaries.first { $0.chat == chat } } : nil,
            canForgetRecall: canForgetRecall, canCompact: currentChat.map(canCompact) ?? false, suite: current.suiteFact,
            orchestrating: current.orchestrates)
    }

    private var lastUsage: Usage? {
        for item in current.transcript.items.reversed() {
            if case .answer(let answer) = item.content, answer.finished { return answer.usage }
        }
        return nil
    }
}

/// What a quit did, for the app's log.
public struct ShutdownReport: Equatable, Sendable {
    /// Whether the open session's child ended within the grace. One that
    /// would not is given up, so the app can quit -- its stop's SIGTERM sent
    /// first (GUI 6a).
    public let ended: Bool
    /// The private fallback's promised delete, when it failed: the CLI's words.
    public let deleteFailure: String?
    /// The promised delete ran while the given-up child was still ending: a
    /// binary before the CLI's 55b may write the chat back as it exits.
    public let deletedWhileEnding: Bool

    public init(ended: Bool, deleteFailure: String?, deletedWhileEnding: Bool = false) {
        self.ended = ended
        self.deleteFailure = deleteFailure
        self.deletedWhileEnding = deletedWhileEnding
    }
}

/// The first of two answers, given once: a wait's, or its limit's.
@MainActor
private final class FirstAnswer {
    var continuation: CheckedContinuation<Bool, Never>?

    func give(_ answer: Bool) {
        continuation?.resume(returning: answer)
        continuation = nil
    }
}

/// A date group of the session list.
public struct ChatGroup: Equatable, Identifiable {
    public let title: String
    public let chats: [ChatSummary]
    public var id: String { title }

    static let order = ["Today", "Yesterday", "Previous 7 days", "Earlier"]

    /// `chats` in the design's groups, in its order, empty groups left out;
    /// a row with no readable date is Earlier.
    public static func grouping(_ chats: [ChatSummary], now: Date, calendar: Calendar = .current) -> [ChatGroup] {
        let today = calendar.startOfDay(for: now)
        func group(_ chat: ChatSummary) -> String {
            guard let updated = chat.updated else { return "Earlier" }
            let day = calendar.startOfDay(for: updated)
            let days = calendar.dateComponents([.day], from: day, to: today).day ?? .max
            switch days {
            case ...0: return "Today"
            case 1: return "Yesterday"
            case 2...7: return "Previous 7 days"
            default: return "Earlier"
            }
        }
        let grouped = Dictionary(grouping: chats, by: group)
        return order.compactMap { title in grouped[title].map { ChatGroup(title: title, chats: $0) } }
    }
}

/// What the inspector shows beside the open session.
public struct Inspector: Equatable {
    /// The session's own row, as `chats list` last read it -- after every
    /// turn: its backend is the one the CLI saved the chat on.
    public let chat: ChatSummary?
    /// The session's saved conversation, once it is written -- `nil` before
    /// its first answered turn.
    public let chatID: String?
    /// The model the session runs on, as the CLI says it: the one its last
    /// answer said answered (`result.model`), else the one its `session`
    /// event named (GUI M10).
    public let model: String?
    public let kind: ModelKind?
    /// The last finished turn's tokens, when the provider reported them.
    public let lastTurn: Usage?
    public let roles: [Field]
    public let rolesFailure: String?
    /// What recall holds, in the count line `chats recall` says it in, on a
    /// binary with the CLI's 52e; `nil` on one without, or unread.
    public let recall: String?
    public let recallFailure: String?
    /// The summaries themselves, newest first, where the binary lists them
    /// (the CLI's M31): each one's name and date; `nil` where it doesn't.
    public let recallSummaries: [RecallListing.Summary]?
    /// The summary chosen, its text shown.
    public let recallSelected: RecallListing.Summary?
    /// Whether Forget has anything to erase.
    public let canForgetRecall: Bool
    /// Whether the session's saved conversation can be compacted from here.
    public let canCompact: Bool
    /// The suite the session runs under -- `pair`, `none`, `fast (the
    /// default)` -- the CLI's word since its M29, a resumed chat's own among
    /// them, else the launch's; `nil` where neither says (GUI M13).
    public let suite: String?
    /// An `execute` session's: whether its root model plays the symphonies on
    /// its own, the CLI's word or the door's flag; `nil` for a chat, or unsaid.
    public let orchestrating: Bool?

    public init(
        chat: ChatSummary?, chatID: String?, model: String?, kind: ModelKind?, lastTurn: Usage?, roles: [Field],
        rolesFailure: String?, recall: String? = nil, recallFailure: String? = nil,
        recallSummaries: [RecallListing.Summary]? = nil, recallSelected: RecallListing.Summary? = nil,
        canForgetRecall: Bool = true, canCompact: Bool = false, suite: String? = nil, orchestrating: Bool? = nil
    ) {
        self.chat = chat
        self.chatID = chatID
        self.model = model
        self.kind = kind
        self.lastTurn = lastTurn
        self.roles = roles
        self.rolesFailure = rolesFailure
        self.recall = recall
        self.recallFailure = recallFailure
        self.recallSummaries = recallSummaries
        self.recallSelected = recallSelected
        self.canForgetRecall = canForgetRecall
        self.canCompact = canCompact
        self.suite = suite
        self.orchestrating = orchestrating
    }

    /// The session's own facts, label and value.
    public var session: [Field] {
        guard let chat else {
            return [Field("Saved", chatID == nil ? "after its first turn" : "yes")]
        }
        var fields = [Field("Name", chat.name), Field("Turns", String(chat.turns))]
        if let updated = chat.updated {
            fields.append(Field("Updated", updated.formatted(date: .abbreviated, time: .shortened)))
        }
        fields.append(Field("Id", chat.id))
        return fields
    }

    /// The model it runs on, and the suite whose members answer.
    public var modelFacts: [Field] {
        var fields: [Field] = []
        if let model { fields.append(Field("Model", model)) }
        if let backend = chat?.backend { fields.append(Field("Backend", backend)) }
        if let pinned = chat?.model { fields.append(Field("Pinned", pinned)) }
        if let kind {
            fields.append(Field("Runs", Self.words(kind)))
        }
        if let suite { fields.append(Field("Suite", suite)) }
        if let orchestrating { fields.append(Field("Orchestrating", orchestrating ? "yes" : "no")) }
        return fields
    }

    /// The last turn's tokens, as reported -- absent is not zero.
    public var turnFacts: [Field] {
        guard let lastTurn else { return [Field("Tokens", "not reported")] }
        return [
            Field("In", lastTurn.inputTokens.map(String.init) ?? "not reported"),
            Field("Out", lastTurn.outputTokens.map(String.init) ?? "not reported"),
        ]
    }

    static func words(_ kind: ModelKind) -> String {
        switch kind {
        case .local: "on this machine"
        case .api: "cloud API, billed"
        case .subscription: "subscription"
        }
    }
}

// MARK: - The lines (GUI M23)

extension SessionLibraryViewModel {
    /// `chats delete -- <id>`: every positional after `--`, so the line needs
    /// no idea of which words are ids (`Argv`, GUI M23).
    public nonisolated static func deleteArguments(_ id: String) -> [String] {
        Argv.line(["chats", "delete"], names: [id])
    }

    /// `chats title -- <id> <title>`: the id and the title after one `--`.
    public nonisolated static func titleArguments(_ id: String, _ title: String) -> [String] {
        Argv.line(["chats", "title"], names: [id, title])
    }

    /// `chats info -- <id>`.
    public nonisolated static func infoArguments(_ id: String) -> [String] {
        Argv.line(["chats", "info"], names: [id])
    }

    /// `chats compact --yes -- <id>`.
    public nonisolated static func compactArguments(_ id: String) -> [String] {
        Argv.line(["chats", "compact"], options: [.flag("--yes")], names: [id])
    }
}
