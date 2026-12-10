import BusinessReads
import BusinessSession
import DataDiscovery
import DataProtocol
import Foundation
import Observation

/// One chat session in the window: the binary found, the session started,
/// its events folded into the transcript, and the user's acts sent back as
/// the protocol's lines -- in the order they were made.
///
/// SwiftUI-free (ADR 0002): everything the window shows is `connection`,
/// `transcript` and `draft`, and everything it does is a method here.
@MainActor
@Observable
public final class SessionViewModel {
    public enum Connection: Equatable {
        /// Not started.
        case idle
        /// Looking for the apogee binary.
        case locating
        /// None found: how to install, and every place looked.
        case missing(hint: String, places: [String])
        /// A session runs on this binary.
        case connected(binary: String, version: String)
    }

    public private(set) var connection: Connection = .idle
    public private(set) var transcript = Transcript()
    /// A served session's ask for the folder it opened in (GUI 7b): the
    /// grant sheet, until the person answers it or the session ends.
    public private(set) var grantRequest: GrantRequest?
    /// What the user is typing.
    public var draft = ""
    /// The conversation this is, by its id: the one it resumed, the one its
    /// `session` event names (`chat_id`, the CLI's M28), or -- from a binary
    /// before M28, which names none -- the one the library found it saved
    /// as. `nil` for a new one not yet known, and for a private one, which
    /// writes none.
    public private(set) var chatID: String?
    /// Whether that conversation is written, so `--resume` can carry it on:
    /// one resumed, or one the library found listed. A chat the CLI names is
    /// written only once a turn of it is answered (M28), so one named and
    /// left unsent is never resumed by its id -- the CLI would refuse it.
    public private(set) var isSaved = false
    /// The conversation's id once it is written: what a relaunch resumes and
    /// reads back, and what Rename and Delete act on.
    public var savedChatID: String? { isSaved ? chatID : nil }
    /// Told every event, after the transcript has folded it: how the library
    /// reads back what a turn changed.
    public var observer: (@MainActor (SessionEvent) -> Void)?
    /// Where the acts the library owns go: a new session, rename, delete ...
    public var onAction: (@MainActor (SessionAction) -> Void)?
    /// Told what each of its launches' discovery found -- and passed over --
    /// before its child opens: the library says an override passed over
    /// (4c).
    public var onLocated: (@MainActor (DiscoveryOutcome) -> Void)?
    /// What the session holds attached, by the path given: the input's chips
    /// -- each `attach` sent, and a saved conversation's own as `chats show`
    /// names them (the path each `attach` gave), so `detach` reaches them.
    public private(set) var attachments: [String] = []
    /// The run settings the session runs on: the launch's, then each change
    /// it took -- a `set` line sent between turns and not refused by name, or
    /// a restart's flags. A relaunch carries them (`launch.settings`).
    public private(set) var settings: RunSettings
    /// The lines made while the session could not take them -- a turn
    /// running or a card standing, or a stop handing the conversation to
    /// another child (GUI 6a) -- held, in order, until the turn ends or the
    /// next child speaks; a child's death keeps them for Start again.
    /// While a question or permission prompt waits the CLI drops every line
    /// but its answer, with no notice, one sent mid-turn before the question
    /// included (52d; machine-mode.md -> The session's own doors): so nothing
    /// is sent, and nothing shown applied, until the session can take it.
    public private(set) var held: [HeldLine] = []
    /// The context window of the session's model in tokens, when the library
    /// could read it (a stored model's `window` in `models list`).
    public var contextWindow: Int?
    /// The models the settings sheet offers: the configured backends a chat
    /// runs on, as the library hands them (`ModelRow.chatBackends`, M4).
    public var modelChoices: [String] = []
    /// Which of `modelChoices` the binary states are base models (the CLI's
    /// APG-28, `ModelRow.baseBackends`): offered, each flagged as one.
    public var baseModelChoices: Set<String> = []

    /// A model choice as a picker shows it: its name, flagged "(base)" when
    /// the binary states it is a base model, which continues text rather
    /// than answering (the CLI's APG-28).
    public func modelChoiceLabel(_ backend: String) -> String {
        Self.modelChoiceLabel(backend, base: baseModelChoices)
    }

    /// The label every chat picker shows a backend by (the session's
    /// settings sheet and the execute door alike).
    public static func modelChoiceLabel(_ backend: String, base: Set<String>) -> String {
        base.contains(backend) ? "\(backend) (base)" : backend
    }
    /// What the window should present for the person: files, settings.
    public var presenting: Presenting?
    /// The folder the session works in, which `@` completes paths from.
    public var folder: URL = FileManager.default.homeDirectoryForCurrentUser
    /// The symphonies `/play` offers in an `execute` session, as `symphonies
    /// list` read them.
    public var plays: [PlayChoice] = []
    /// The config's default suite, the one an `execute` opened without
    /// `--suite` runs under; empty when none is set, `nil` unread.
    public var defaultSuite: String?
    /// The suites the chooser offers, each with the CLI's word on its fit,
    /// as the library read them when the chooser was asked for.
    public var suiteChoices: [SuiteChoice] = []
    /// The last turn sent, for Try again.
    public private(set) var lastSent: String?

    private let starter: any ChatStarting
    /// What reads a saved conversation's earlier turns back (`chats show`);
    /// `nil` reads none, and a resumed session says its turns aren't shown.
    private let reader: (any CommandRunning)?
    private var launch: ChatLaunch
    private var session: (any ChatSession)?
    private var outbox: AsyncStream<Outbound>.Continuation?
    /// Its child is being ended to free it, not for good.
    private var pausing = false
    /// The next child opens on an empty transcript (`start`), so a saved
    /// conversation's earlier turns are read back beside it. A pause's
    /// resume and a restart keep their rows, and read nothing again.
    private var readsEarlier = false
    /// The session's run: located, opened, its events read to the end.
    private var running: Task<Void, Never>?
    /// The launch in flight -- its binary being located, no child yet -- by
    /// its number; `nil` once it has opened its child, or when none is. A
    /// stop or a pause calls it off and a newer launch supersedes it: either
    /// way it opens no child, so the one-live-child law holds in that window
    /// too.
    private var launching: Int?
    private var launches = 0
    /// The launch whose child `session` and `outbox` are, by its number: a
    /// child's leaving clears them only while they are still its own -- a
    /// newer launch may have opened its child while the old one's last
    /// events were still being read (CI fix, 2026-12-08).
    private var childLaunch: Int?
    /// Whether any child of this session has spoken: until one has, a line
    /// held is sent once the session starts, not "once it is back" (GUI 6a).
    private var everSpoke = false
    /// The shutdown, once asked: every later ask joins it, and nothing starts
    /// the session again.
    private var ending: Task<Void, Never>?
    /// The `set` lines sent whose replies are still to come.
    private var setsSent: [SetSent] = []
    /// The suite a switch moved the session from, until the child it made
    /// speaks: one that ends first -- the CLI refused the suite at launch --
    /// is put back on it.
    private var switching: SuiteFlags?
    /// The vocabulary's date the last child that spoke announced: whether
    /// this binary says a suite's admission at launch itself (the CLI's M29).
    private var vocabulary: String?
    /// A suite move held over the turn that just ended, waiting for the
    /// library's read of the list after it (`movesAfterReadBack`).
    private var moveAfterRead: SuiteFlags?
    /// Whether a suite move released by a turn's end waits for that read
    /// (`runHeldMove()`) -- kept, not made, until the library has read the
    /// list after the turn.
    public var moveAwaitsReadBack: Bool { moveAfterRead != nil }

    /// Whether a suite move held over a turn waits, once the turn ends, for
    /// whoever reads the conversation back -- the library, which runs it
    /// (`runHeldMove()`) after its post-turn `chats list` read -- so whether
    /// the turn is written, and the conversation carried on by `--resume`, is
    /// the list's word (GUI M10: learned from the list, not inferred). With
    /// none set, the move is made at the turn's end (GUI 6a).
    public var movesAfterReadBack = false

    /// What a launch says of its suite: `--suite` and `--force`.
    private struct SuiteFlags {
        var suite: String?
        var force: Bool
    }

    /// A `set` line sent: the settings it moved, in the order the CLI answers
    /// them, and what each was before it.
    private struct SetSent {
        var keys: [String]
        var before: RunSettings
    }

    /// A saved conversation read back: its turns, and what the read said on
    /// stderr from a binary whose document carries no `warnings`.
    private struct EarlierRead: Sendable {
        let chat: SavedChat
        let stderr: [String]
    }

    /// The grace a child is given to go when asked -- its input closed, a turn
    /// in it cancelled -- before it is terminated (`ChatSession.stop`); the
    /// library's quit waits on a child no longer than this.
    public static let grace: Duration = .seconds(5)

    /// A line to write, queued so lines leave in the order the user made them.
    private enum Outbound {
        case user(String)
        case answer(String)
        case cancel
        case attach(String)
        case detach(String)
        case set(RunSettings)
        case compact
    }

    /// A new chat.
    public convenience init(starter: any ChatStarting) {
        self.init(starter: starter, launch: ChatLaunch())
    }

    /// A chat started as `launch` says -- new, or resuming a saved one, whose
    /// earlier turns are then not read back.
    public convenience init(starter: any ChatStarting, launch: ChatLaunch) {
        self.init(starter: starter, launch: launch, reader: nil)
    }

    /// A chat started as `launch` says; a saved conversation it opens is
    /// read back through `reader` -- `chats show <id>` -- and its earlier
    /// turns drawn above the live ones (the CLI's M27).
    public init(starter: any ChatStarting, launch: ChatLaunch, reader: (any CommandRunning)?) {
        self.starter = starter
        self.reader = reader
        self.launch = launch
        chatID = launch.resume
        isSaved = launch.resume != nil
        settings = launch.settings
        if let folder = launch.folder { self.folder = folder }
    }

    /// An `execute` session (its door's), rather than a chat.
    public var isExecute: Bool { launch.execute != nil }

    /// What an `execute` session runs as: `execute · suite duo ·
    /// orchestrating · in ingest`. Its suite and whether it orchestrates are
    /// the CLI's word where its `session` event says them (the CLI's M29);
    /// from a binary before it, the door's own flags -- or the config's
    /// default suite, read -- and no count is guessed.
    public var executeBanner: String? {
        guard launch.execute != nil else { return nil }
        // Its words are a banner, never a line: the leading word is put in
        // after, so the argv rule does not read the list as a command.
        var parts: [String] = []
        if let suite = knownSuite {
            parts.append(suite.name.map { "suite \($0)" + (suite.note.map { ", \($0)" } ?? "") } ?? "no suite")
        }
        if orchestrates == true { parts.append("orchestrating") }
        if let folder = launch.folder { parts.append("in \(folder.lastPathComponent)") }
        parts.insert("execute", at: 0)
        return parts.joined(separator: " · ")
    }

    /// Whether an `execute` session's root model may play the symphonies on
    /// its own: the CLI's word (M29) -- `--orchestrate`, or the suite's
    /// `orchestrate: true` -- else the door's flag where it passed one; `nil`
    /// for a chat, or where neither says.
    public var orchestrates: Bool? {
        guard let execute = launch.execute else { return nil }
        return transcript.orchestrating ?? (execute.orchestrate ? true : nil)
    }

    /// The word for none: `--suite off`.
    public static let noSuite = ChatLaunch.noSuite

    /// The suite the session was launched under, as its flags said it: a
    /// name, `off` for none, or `nil` -- left to the CLI.
    public var suite: String? { launch.namedSuite }

    /// The suite the session runs under, by the name the chooser offers --
    /// `off` for none: the CLI's word where its `session` event says it (the
    /// CLI's M29), else the launch's flag; `nil` where neither says.
    public var runningSuite: String? {
        switch transcript.suite {
        case .named(let name)?: name
        case .noSuite?: ChatLaunch.noSuite
        case nil: launch.namedSuite
        }
    }

    /// What the session runs under: `suite pair`, `no suite`, `suite fast,
    /// the default`. The CLI's word where its `session` event names it (the
    /// CLI's M29) -- a resumed chat's own suite among them -- else as far as
    /// the launch's flags and the config say. `nil` where only the CLI knows
    /// and has not said: a saved chat resumed with no `--suite` on a binary
    /// before M29, whose silence is never read as none.
    public var suiteWords: String? {
        knownSuite.map { suite in
            suite.name.map { "suite \($0)" + (suite.note.map { ", \($0)" } ?? "") } ?? "no suite"
        }
    }

    /// The suite as the inspector says it: `pair`, `none`, `fast (the
    /// default)`; `nil` where it is not known.
    public var suiteFact: String? {
        knownSuite.map { suite in
            suite.name.map { $0 + (suite.note.map { " (\($0))" } ?? "") } ?? "none"
        }
    }

    /// The suite the session runs under -- `name` `nil` for none -- with what
    /// is known of how it came to: the default the launch left it to, or one
    /// forced past the CLI's memory refusal. The `session` event's word
    /// first; the launch's flags and the config's default where it says none.
    private var knownSuite: (name: String?, note: String?)? {
        func note(_ name: String) -> String? {
            if launch.namedSuite == name { return launch.forceSuite ? "forced past its memory" : nil }
            if launch.namedSuite == nil, launch.resume == nil, defaultSuite == name { return "the default" }
            return nil
        }
        switch transcript.suite {
        case .named(let name)?: return (name, note(name))
        case .noSuite?: return (nil, nil)
        case nil: break
        }
        switch launch.namedSuite {
        case ChatLaunch.noSuite?:
            return (nil, nil)
        case let name?:
            return (name, note(name))
        case nil:
            guard launch.resume == nil, let defaultSuite else { return nil }
            return defaultSuite.isEmpty ? (nil, nil) : (defaultSuite, "the default")
        }
    }

    /// The model the launch names with `-m`, when it names one: what a
    /// launch the CLI refused may be chosen again for.
    public var launchModel: String? { launch.settings.model }

    /// Whether the session can move to another suite: one shut down or with
    /// no binary cannot, nor a conversation nothing of which is written once
    /// it has a turn -- no `--resume` could carry it on.
    public var canSwitchSuite: Bool {
        if isShutDown || isLostIfEnded { return false }
        if case .missing = connection { return false }
        return true
    }

    /// Whether a turn has been sent in what the window shows.
    public var hasTurns: Bool {
        transcript.items.contains { if case .user = $0.content { true } else { false } }
    }

    /// How this session is kept private, when it is.
    public var privateMode: PrivateMode? {
        if launch.privately || transcript.isPrivate { return .nothingWritten }
        return launch.noRecall ? .deletedOnClose : nil
    }

    /// Whether ending its child would lose the conversation for good: one
    /// that writes nothing (`--private`, so no chat id), a turn sent in it,
    /// its child not ended. No `--resume` can carry it on -- the CLI refuses
    /// `--private` with `--resume` -- so the library never pauses it, and a
    /// switch away asks first. An ordinary session, or a private one with no
    /// turn yet, loses nothing by a pause.
    public var isLostIfEnded: Bool {
        guard privateMode == .nothingWritten, chatID == nil, transcript.status != .ended else { return false }
        return transcript.items.contains { if case .user = $0.content { true } else { false } }
    }

    /// What a private session's state says of what is kept.
    public static func privateWords(_ mode: PrivateMode) -> String {
        switch mode {
        case .nothingWritten: "Nothing of this session is written: no transcript, no recall in later sessions."
        case .deletedOnClose: "Never recalled in later sessions, and deleted when you close it. This apogee writes it until then."
        }
    }

    /// The library found this session saved as `id` -- listed by `chats
    /// list` -- so it is written: the guess's chat on a binary before the
    /// CLI's M28, or the chat its `session` event named, once it is listed.
    /// An id, once known, stays.
    public func identify(_ id: String) {
        if chatID == nil {
            chatID = id
        }
        if chatID == id {
            isSaved = true
        }
    }

    /// The chat this session's `session` event names (`chat_id`, the CLI's
    /// M28): the binary's word, so it is the one this is, at once -- written
    /// only once a turn of it is answered, which the library reads back.
    private func named(_ id: String) {
        guard chatID != id else { return }
        chatID = id
        isSaved = false
    }

    /// A new child opens on a fresh chat, not resuming one: a chat named
    /// but never written is let go, so the child's own `session` event names
    /// the one it writes.
    private func forgetUnsaved() {
        if !isSaved { chatID = nil }
    }

    // MARK: - The session

    /// Finds the binary and starts a session on it; again after one has ended
    /// or none was found -- never once it has been shut down.
    public func start() {
        guard !isShutDown else { return }
        switch connection {
        case .locating: return
        case .connected where transcript.status != .ended: return
        default: break
        }
        connection = .locating
        transcript = Transcript()
        // A new child on an empty transcript: nothing the last one was sent
        // stands for it -- a saved conversation's attachments come back with
        // its read. What was held for the last one still waits: it is sent
        // once the new child speaks, as a resume or a restart sends it (GUI
        // 6a), so Start again never drops it.
        setsSent = []
        attachments = []
        readsEarlier = true
        forgetUnsaved()
        beginLaunch()
    }

    /// Begins a launch -- the binary located, then its child opened -- by its
    /// own number, superseding any launch still locating.
    private func beginLaunch() {
        // A launch begins only once the last child has ended: its input is
        // let go now, though its last events may still be being read, so no
        // line made from here reaches it (CI fix, 2026-12-08).
        if outbox != nil || session != nil {
            outbox?.finish()
            outbox = nil
            session = nil
            childLaunch = nil
            grantRequest = nil
        }
        launches += 1
        let number = launches
        launching = number
        running = Task { await connect(number) }
    }

    /// Calls the launch in flight off, if one is still locating: it opens no
    /// child. Its task is cancelled too, so a locate that heeds cancellation
    /// stops early.
    private func callOffLaunch() {
        guard launching != nil else { return }
        launching = nil
        running?.cancel()
    }

    private func connect(_ number: Int) async {
        let located = await starter.locateBinary()
        // Called off while the binary was located -- stopped, paused, or
        // superseded by a newer launch: no child is opened. The open below is
        // synchronous on the main actor, so no stop can land between this
        // check and the child: one asked from here on finds `session` set.
        guard launching == number else { return }
        launching = nil
        onLocated?(located)
        let readsEarlier = self.readsEarlier
        self.readsEarlier = false
        switch located {
        case .notFound(let skipped, let channel):
            // The channel's own install line: on the dev channel, the CLI's
            // dev install, never the release installer (GUI M18).
            connection = .missing(
                hint: channel.installHint,
                places: skipped.map { "\($0.candidate.url.path): \($0.reason)" })
        case .unreachable(let server, let reason):
            // A paired server in use did not answer (GUI 7a): said, with how
            // to get on -- never a fall back to this Mac.
            connection = .missing(
                hint: "\(server) is unreachable. The app never falls back to this Mac: Try again, or choose This Mac from the connection in the toolbar.",
                places: [reason])
        case .found(let found, _):
            connection = .connected(binary: found.url.path, version: found.version)
            var launch = self.launch
            launch.resume = savedChatID
            // A saved conversation opened afresh: its earlier turns are read
            // beside the child starting, and handed to the transcript before
            // its first event -- the events wait in the stream until the read
            // has answered, so whichever comes first, the earlier turns stand
            // above the live ones and the notice is never drawn over them.
            var earlier = readsEarlier ? readEarlier(binary: found.url) : nil
            let session = starter.openChat(binary: found.url, launch: launch)
            self.session = session
            childLaunch = number
            if let asking = session as? any GrantAsking {
                // A served session that may offer this Mac's folder (GUI 7b):
                // its ask is the grant sheet.
                Task { [weak self] in
                    for await ask in asking.grantRequests { self?.grantRequest = ask }
                }
            }
            let (lines, outbox) = AsyncStream.makeStream(of: Outbound.self)
            self.outbox = outbox
            let unsent: @MainActor (String) -> Void = { [weak self] text in self?.transcript.notSent(text) }
            Task { await Self.write(lines, to: session, unsent: unsent) }
            var spoke = false
            var refusal: String?
            for await event in session.events {
                if let read = earlier {
                    earlier = nil
                    if let read = await read.value { readBack(read) }
                }
                if case .ended(let end) = event, !pausing, !spoke, switching != nil {
                    // The child a switch made ended before it spoke: the CLI
                    // refused the suite at launch, in these words.
                    refusal = end.stderrTail.lastLine ?? end.message
                }
                if case .ended = event, pausing {
                    // Freed, not finished: no ending card.
                    pausing = false
                    transcript.paused()
                } else if case .ended = event, refusal != nil, !isShutDown {
                    // The switch is put back below, said in the CLI's words:
                    // no refusal card beside it, no Try again of a launch
                    // already being made again.
                } else {
                    transcript.apply(event)
                }
                if case .event(let event) = event {
                    if case .session(let info) = event.kind {
                        spoke = true
                        everSpoke = true
                        switching = nil
                        vocabulary = info.capabilities?.schema
                        // The chat it writes, in the binary's word (M28) --
                        // a private one writes none, whatever it says.
                        if let id = info.chatID, privateMode != .nothingWritten { named(id) }
                    }
                    heard(event)
                }
                // The turn ended: what waited for it goes now, before any
                // line the person makes next.
                releaseHeld(afterTurn: Self.endsTurn(event))
                observer?(event)
            }
            outbox.finish()
            if childLaunch == number {
                childLaunch = nil
                self.outbox = nil
                self.session = nil
                grantRequest = nil
            }
            if let refusal, let before = switching { putSuiteBack(before, refusal: refusal) }
        }
    }

    /// `chats show <id>` for the saved conversation this session opens, run
    /// beside its child; `nil` when there is none to read -- a new chat, or
    /// no reader. It answers `nil` too when the binary has no such read (one
    /// before the CLI's M27 refuses it) or prints no chat: the session's own
    /// notice then says the earlier turns are kept, as before.
    private func readEarlier(binary: URL) -> Task<EarlierRead?, Never>? {
        guard let reader, let id = savedChatID else { return nil }
        return Task {
            let read = await reader.readKeepingStderr(binary: binary, SavedChat.arguments(id: id))
            guard let chat = read.outcome.document.flatMap(SavedChat.init(document:)) else { return nil }
            // A binary before the CLI's 55b says what it could not read on
            // stderr alone; one with it says it in the document.
            return EarlierRead(chat: chat, stderr: chat.warnings == nil ? read.stderrLines : [])
        }
    }

    /// The saved conversation read back: its turns above the live ones, what
    /// the read could not carry over at their head, and what it holds
    /// attached as chips.
    private func readBack(_ read: EarlierRead) {
        transcript.earlier(read.chat, stderr: read.stderr)
        for attachment in read.chat.attachments where !attachments.contains(attachment.name) {
            attachments.append(attachment.name)
        }
    }

    /// Writes the queued lines one at a time, in order; a turn whose line
    /// the child could not take -- its input closed by a stop, or the child
    /// gone -- is handed to `unsent`, never left drawn as sent (GUI 6a).
    private static func write(
        _ lines: AsyncStream<Outbound>, to session: any ChatSession, unsent: @escaping @MainActor (String) -> Void
    ) async {
        for await line in lines {
            switch line {
            case .user(let text):
                do { _ = try await session.send(user: text) } catch { unsent(text) }
            case .answer(let text): try? await session.answer(text)
            case .cancel: try? await session.cancel()
            case .attach(let path): try? await session.attach(path: path, graph: nil)
            case .detach(let path): try? await session.detach(path: path)
            case .set(let settings): try? await session.set(settings)
            case .compact: try? await session.compact()
            }
        }
    }

    /// Ends the session for good: a launch still locating its binary is
    /// called off, so it opens no child; a turn in flight is cancelled and the
    /// child asked to go, terminated only if it will not. Every later call
    /// joins the first, and nothing starts the session again.
    public func shutDown() async {
        if ending == nil {
            callOffLaunch()
            ending = Task { await session?.stop(grace: Self.grace) }
        }
        await ending?.value
    }

    /// The shutdown given up on -- the app quitting once the grace has
    /// passed: the child's stop escalated to its SIGTERM now, rather than at
    /// its own deadline, so the child is signalled before the app goes (GUI
    /// 6a). The stop's kill after it is not waited for (4a). Nothing without
    /// a child.
    public func terminateNow() async {
        await session?.terminateNow()
    }

    /// Whether it has been shut down: ended for good, never started again.
    public var isShutDown: Bool { ending != nil }

    /// Whether it holds a child, or is launching one: what the one-live-child
    /// law counts.
    public var isLive: Bool { session != nil || launching != nil }

    /// Whether its child was ended to free it, to be resumed when it is back
    /// in view.
    public var isPaused: Bool { transcript.status == .paused }

    /// Ends the child to free it -- its model unloads -- keeping the
    /// conversation shown; `resume()` carries it on with `--resume`. Returns
    /// once the child has gone. A session still locating its binary has its
    /// launch called off, and is paused before it has a child. One already
    /// shut down -- a close or a quit under way -- is not paused, but waited
    /// for: the call returns once its child has gone, so what follows it --
    /// a rename on a binary that would save its own title back -- lands after
    /// the child's exit save (GUI 6a).
    public func pause() async {
        if let ending {
            await ending.value
            return
        }
        guard transcript.status != .ended, !isPaused else { return }
        if let session {
            pausing = true
            // Nothing reaches a child that is going: Send is off and the input
            // says why, and a line made now waits for the next child (6a).
            transcript.restarting()
            await session.stop(grace: Self.grace)
            // Returns once its events are read to the end: paused, not pausing.
            await running?.value
        } else if launching != nil {
            callOffLaunch()
            transcript.paused()
        }
    }

    /// Carries a paused session on: a new child resuming the saved
    /// conversation. One that was never saved -- no turn answered, or its id
    /// never found -- starts afresh instead, since nothing of it could be
    /// resumed.
    public func resume() {
        guard isPaused, !isShutDown else { return }
        if savedChatID == nil {
            forgetUnsaved()
            transcript = Transcript()
        } else {
            transcript.reopening()
        }
        beginLaunch()
    }

    // MARK: - The user's acts

    /// Whether the draft can be sent now.
    public var canSend: Bool {
        transcript.acceptsInput && outbox != nil
            && !draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    /// Whether there is a turn to stop.
    public var canCancel: Bool { transcript.turnInFlight && outbox != nil }

    /// Sends the draft as a turn.
    public func submit() {
        let text = draft.trimmingCharacters(in: .whitespacesAndNewlines)
        guard canSend else { return }
        draft = ""
        send(text)
    }

    private func send(_ text: String) {
        guard let outbox else { return }
        lastSent = text
        transcript.userSent(text)
        outbox.yield(.user(text))
    }

    /// Sends the last turn again, as typed, after a turn failed -- whatever
    /// is in the draft stays there.
    public func retry() {
        guard let lastSent, transcript.acceptsInput else { return }
        send(lastSent)
    }

    /// Sends again, as typed, a turn whose line never reached the child
    /// (`TranscriptItem.Content.notSent`), once the session takes a turn.
    public func resend(_ text: String) {
        guard transcript.acceptsInput, outbox != nil else { return }
        send(text)
    }

    /// The turn Continue sends after an answer cut off at its output cap
    /// (APG-25): the model's own words go on from where they stopped.
    public nonisolated static let continuation = "Please continue."

    /// Asks the model to go on with an answer cut off at its output cap
    /// (APG-25), as a turn of its own -- whatever is in the draft stays there.
    public func continueAnswer() {
        guard transcript.acceptsInput, outbox != nil else { return }
        send(Self.continuation)
    }

    /// Whether the cut-off answer `id` offers Continue: no turn has been sent
    /// since it, so going on still follows it.
    public func canContinue(_ id: Int) -> Bool {
        !transcript.items.contains { item in
            guard item.id > id, case .user = item.content else { return false }
            return true
        }
    }

    /// Whether the not-sent row `id` offers Send again: no turn has been sent
    /// since it.
    public func canResend(_ id: Int) -> Bool {
        !transcript.items.contains { item in
            guard item.id > id, case .user = item.content else { return false }
            return true
        }
    }

    // MARK: - The input's reach

    /// Whether the session takes `detach`, `set`, `compact` -- the CLI's 52d,
    /// announced in its `capabilities.accepts`.
    public var canDetach: Bool { transcript.accepts.contains("detach") }
    public var canSet: Bool { transcript.accepts.contains("set") }
    public var canCompact: Bool { transcript.accepts.contains("compact") }

    /// Whether the session takes a line now: its child is there, no turn
    /// runs and no card stands -- between turns, or before the first.
    public var takesLinesNow: Bool {
        guard outbox != nil, transcript.standingCard == nil else { return false }
        switch transcript.status {
        case .ready, .connecting: return true
        default: return false
        }
    }

    /// The settings the sheet starts from: what the session runs on, with
    /// what is held for it laid over.
    public var intendedSettings: RunSettings {
        held.reduce(settings) { settings, line in
            if case .set(let change) = line { settings.merging(change) } else { settings }
        }
    }

    /// What the strip above the input says of the held lines: when they go,
    /// then each in a few words -- `nil` when nothing is held. The when
    /// follows the session (GUI 6a): this turn's end while one runs or a card
    /// stands; once the session is back while its child is stopped for
    /// another, paused or starting; once it starts while no child of it has
    /// spoken yet; when it starts again once it has ended -- its child dead,
    /// or no binary found -- since no turn is there to end. Nothing once it
    /// is shut down: no child will ever take them.
    public var heldWords: String? {
        guard !held.isEmpty, !isShutDown else { return nil }
        let lead = switch heldUntil {
        case .turnEnds: "Sent when this turn ends"
        case .back: "Sent once the session is back"
        case .started: "Sent once the session starts"
        case .startedAgain: "Sent when the session starts again"
        }
        return lead + ": " + held.map(\.words).joined(separator: " · ")
    }

    /// Why the held lines wait, as the strip's help says it.
    public var heldHelp: String {
        switch heldUntil {
        case .turnEnds: "A session takes these between turns; sent now, the turn's question would drop them."
        case .back: "Nothing reaches the session while its child is stopped or started; these go to the next one as soon as it speaks."
        case .started: "Nothing reaches the session before its child has started; these go to it as soon as it speaks."
        case .startedAgain: "The session ended before these were sent; they go to it once it starts again, as soon as it speaks."
        }
    }

    /// What the settings sheet says of when a change takes, as `apply`
    /// makes it: by the `set` line from the next turn -- sent now, at this
    /// turn's end, or once the session is back from a stop or a pause (GUI
    /// 6a) -- by starting an ended session again with it, whatever the
    /// build, or, on a build without `set`, by a restart. Nothing once it is
    /// shut down.
    public var settingsFooter: String {
        guard !isShutDown else { return "The session is closing: nothing is changed." }
        if heldUntil == .startedAgain { return "The session has ended: applying starts it again with the change." }
        guard canSet else {
            return "This apogee changes these by restarting the session: the conversation carries on (--resume), and a local model loads again."
        }
        if takesLinesNow { return "Applied from the next turn; apogee says each change." }
        return switch heldUntil {
        case .turnEnds: "A turn is running: the change is sent when it ends, and applied from the turn after; apogee says each change."
        case .back: "The session isn't running right now: the change is sent once it is back, and applied from the next turn; apogee says each change."
        case .started: "The session is starting: the change is sent once it has started, and applied from its first turn; apogee says each change."
        case .startedAgain: "The session has ended: applying starts it again with the change."
        }
    }

    /// When a line held now goes, by the session's state.
    private enum HeldUntil {
        /// At the turn's end: one runs, or a card stands.
        case turnEnds
        /// Once the next child speaks: a stop hands the session on, it is
        /// paused, or its child is starting.
        case back
        /// Once its first child speaks: none of its children has spoken yet.
        case started
        /// Once it is started again: it ended, or no binary was found.
        case startedAgain
    }

    private var heldUntil: HeldUntil {
        if case .missing = connection { return .startedAgain }
        switch transcript.status {
        case .ended: return .startedAgain
        case .restarting, .paused, .connecting: return everSpoke ? .back : .started
        case .ready, .thinking, .working, .answering, .waiting, .stopping: return .turnEnds
        }
    }

    /// Whether a line made now will reach a child: one is there, or one is
    /// to come -- a launch locating its binary, a stop that starts another, a
    /// session paused to be resumed. Never once it is shut down or has ended,
    /// nor with no binary found (GUI 6a).
    private var childToCome: Bool {
        guard !isShutDown else { return false }
        // Ended is ended, though its last events are still being read to the
        // end of its stream: no line reaches the child that died.
        if transcript.status == .ended { return false }
        if outbox != nil { return true }
        if case .missing = connection { return false }
        return true
    }

    /// Attaches a file, folder or glob: its outcome arrives as notices. Made
    /// mid-turn, or while a stop hands the conversation to another child, it
    /// waits until a child takes it -- no chip until then (GUI 6a).
    public func attach(_ path: String) {
        guard childToCome else { return }
        sendOrHold(.attach(path))
    }

    /// Detaches it, where the build takes `detach`; else there is no way to,
    /// and the chip offers none (the design's G2 fallback). Made mid-turn, or
    /// during a stop, it waits until a child takes it, the chip as it was.
    public func detach(_ path: String) {
        guard canDetach, childToCome else { return }
        sendOrHold(.detach(path))
    }

    /// Compacts the conversation now, where the build takes `compact`.
    public func compact() {
        guard canCompact, childToCome else { return }
        sendOrHold(.compact)
    }

    /// Moves the run settings. A build that takes `set` moves them from the
    /// next turn and says each -- sent between turns, so held while a turn
    /// runs; an older one is restarted with the new flags, carrying the
    /// conversation on with `--resume`, and the app says so. Either way a
    /// relaunch after carries them.
    public func apply(_ change: RunSettings) async {
        guard !change.isEmpty, !isShutDown else { return }
        if canSet, childToCome {
            sendOrHold(.set(change))
            return
        }
        // A `set` still held -- made for a turn that ended in the child's
        // death -- goes into the relaunch's flags with this change, under it:
        // never sent after it to the new child, so the person's latest word
        // is the one the session runs on (GUI 6a).
        let applied = takeHeldSets().merging(change)
        settings = settings.merging(applied)
        launch.settings = settings
        let carried = savedChatID != nil || !transcript.items.contains { if case .user = $0.content { true } else { false } }
        if heldUntil == .startedAgain {
            // No child to restart -- one ended, refused its launch, or none
            // was found: the session starts again on the change.
            transcript.note(
                carried
                    ? "starting again with \(Self.words(applied))"
                    : "starting again with \(Self.words(applied)) -- the earlier turns can't be carried on: this session isn't in the saved list")
        } else {
            transcript.note(
                carried
                    ? "restarting with \(Self.words(applied)) -- this apogee changes settings by restarting the session; the conversation carries on, and a local model loads again"
                    : "restarting with \(Self.words(applied)) -- the earlier turns can't be carried on: this session isn't in the saved list")
        }
        await restart()
    }

    /// The `set` lines held, taken out of `held` and laid over one another
    /// in the order made; the other lines stay held.
    private func takeHeldSets() -> RunSettings {
        let sets = held.compactMap { if case .set(let change) = $0 { change } else { nil } }
        held.removeAll { if case .set = $0 { true } else { false } }
        return sets.reduce(RunSettings()) { $0.merging($1) }
    }

    /// Ends the child and starts it again on `launch`, resuming the saved
    /// conversation when there is one. A launch still locating is superseded;
    /// a session shut down while the old child went starts nothing.
    private func restart() async {
        if let session, transcript.status != .ended {
            pausing = true
            // As a pause does: nothing is sent to the child that is going
            // (GUI 6a).
            transcript.restarting()
            await session.stop(grace: Self.grace)
            await running?.value
        } else {
            callOffLaunch()
        }
        guard !isShutDown else { return }
        if savedChatID == nil {
            forgetUnsaved()
            transcript = transcript.restarted()
        } else {
            transcript.reopening()
        }
        beginLaunch()
    }

    /// `line` now if the session takes it, else held for the turn's end --
    /// held too behind lines still waiting for a child that has not spoken
    /// yet, so the lines reach it in the order made (GUI 6a).
    private func sendOrHold(_ line: HeldLine) {
        if takesLinesNow && held.isEmpty { sendLine(line) } else { held.append(line) }
    }

    /// What was held, in the order made, once the session can take it -- a
    /// suite's move last, since it restarts the child the lines go to. A move
    /// released by a turn's end waits for the library's read of the list
    /// after it, where the library runs it (`movesAfterReadBack`).
    private func releaseHeld(afterTurn: Bool = false) {
        guard !held.isEmpty, takesLinesNow else { return }
        let lines = held
        held = []
        let moves = lines.filter { if case .suite = $0 { true } else { false } }
        lines.filter { !moves.contains($0) }.forEach(sendLine)
        guard case .suite(let suite, let force)? = moves.last else { return }
        if afterTurn && movesAfterReadBack {
            moveAfterRead = SuiteFlags(suite: suite, force: force)
        } else {
            Task { await moveSuite(to: suite, force: force) }
        }
    }

    /// Whether `event` ends the turn: its `result`, or its `error`.
    private static func endsTurn(_ event: SessionEvent) -> Bool {
        guard case .event(let event) = event else { return false }
        switch event.kind {
        case .result, .error: return true
        default: return false
        }
    }

    /// The suite move held over the turn that just ended, made now that the
    /// list has been read after it -- the conversation known written, and so
    /// carried on, or not (GUI 6a). Held again if a turn has begun since;
    /// nothing when no move waits.
    public func runHeldMove() async {
        guard let move = moveAfterRead, let suite = move.suite else { return }
        moveAfterRead = nil
        if midTurn {
            held.append(.suite(suite, force: move.force))
            return
        }
        await moveSuite(to: suite, force: move.force)
    }

    // MARK: - The suite

    /// Moves the session under `suite` -- `off` for none -- as the CLI's
    /// `/suite` does, `force` running one it prices over this machine's
    /// memory. Machine mode has no line for it -- `set` refuses a suite whole,
    /// and slash commands are the terminal's -- so the session restarts with
    /// `--suite`, the conversation carried on by `--resume`, and the
    /// transcript says so (the open call's default, GUI 4i). Made while a turn
    /// runs or a card stands, it waits for the turn's end, as a line does.
    /// The conversation moves to the suite's chat member, as `/suite` moves
    /// it: the relaunch carries no `-m`, which would win over it. A suite the
    /// CLI refuses at launch is put back, said in its words, and the session
    /// carries on under the one before.
    public func switchSuite(to suite: String, force: Bool = false) async {
        guard canSwitchSuite, !(isExecute && suite == ChatLaunch.noSuite) else { return }
        held.removeAll { if case .suite = $0 { true } else { false } }
        moveAfterRead = nil
        guard suite != runningSuite || force != launch.forceSuite else { return }
        if midTurn {
            held.append(.suite(suite, force: force))
            return
        }
        await moveSuite(to: suite, force: force)
    }

    /// A turn runs, or is stopping, or a card waits on the person -- or the
    /// child is already being stopped for another: a restart now would end
    /// what the turn is doing, or start a second.
    private var midTurn: Bool {
        if case .stopping = transcript.status { return true }
        if transcript.status == .restarting { return true }
        return transcript.turnInFlight || transcript.standingCard != nil
    }

    private func moveSuite(to suite: String, force: Bool) async {
        guard !isShutDown else { return }
        let before = SuiteFlags(suite: launch.namedSuite, force: launch.forceSuite)
        launch.name(suite: suite, force: force)
        settings.model = nil
        launch.settings.model = nil
        transcript.forgetSuite()
        // On a binary that says a suite's admission itself (the CLI's M29),
        // its notice says the move once the child under the suite speaks:
        // the app's own line would say the same again. It stands where the
        // CLI says nothing -- none, which has no admission -- or where it says
        // more: earlier turns that can't be carried on (GUI M13's default).
        let saysItself = (vocabulary ?? "") >= MachineProtocol.namesSuite && suite != ChatLaunch.noSuite
            && (savedChatID != nil || !hasTurns)
        if !saysItself {
            transcript.note(Self.moveWords(suite, force: force, turns: hasTurns, carried: savedChatID != nil))
        }
        switching = before
        // Not running now -- paused, never started, or still locating its
        // binary -- the launch to come carries the flags; else a new child.
        if isPaused || connection == .idle || launching != nil { return }
        await restart()
    }

    /// The suite put back after the CLI refused the one asked for, and the
    /// session started again under it.
    private func putSuiteBack(_ before: SuiteFlags, refusal: String) {
        switching = nil
        let asked = launch.namedSuite
        launch.name(suite: before.suite, force: before.force)
        transcript.forgetSuite()
        transcript.note(
            "not moved to \(Self.suiteName(asked)): \(refusal) -- the session carries on under \(Self.suiteName(before.suite))")
        guard !isShutDown else { return }
        if savedChatID == nil {
            forgetUnsaved()
            transcript = transcript.restarted()
        } else {
            transcript.reopening()
        }
        beginLaunch()
    }

    /// A suite flag in words: `suite pair`, `no suite`, `the suite it had`.
    nonisolated static func suiteName(_ suite: String?) -> String {
        switch suite {
        case ChatLaunch.noSuite?: "no suite"
        case let name?: "suite \(name)"
        case nil: "the suite it had"
        }
    }

    /// What a move says in the transcript: where to, by which flags, and what
    /// becomes of the conversation.
    nonisolated static func moveWords(_ suite: String, force: Bool, turns: Bool, carried: Bool) -> String {
        let flags = "--suite \(suite)" + (force ? " --force" : "")
        let off = suite == ChatLaunch.noSuite
        guard turns else {
            return off ? "starting with no suite (\(flags))" : "starting under suite \(suite) (\(flags))"
        }
        let to = off ? "leaving the suite (\(flags))" : "switching to suite \(suite) (\(flags))"
        let how = carried
            ? "the conversation carries on" + (off ? " on its model" : " on the suite's chat member") + ", and a local model loads again"
            : "the earlier turns can't be carried on: this session isn't in the saved list"
        return "\(to) -- machine mode carries no suite, so the session restarts under it; \(how)"
    }

    /// Writes `line`, and shows what it does from now: the chip, the setting.
    private func sendLine(_ line: HeldLine) {
        guard let outbox else { return }
        transcript.lineSent()
        switch line {
        case .attach(let path):
            if !attachments.contains(path) { attachments.append(path) }
            outbox.yield(.attach(path))
        case .detach(let path):
            attachments.removeAll { $0 == path }
            outbox.yield(.detach(path))
        case .set(let change):
            setsSent.append(SetSent(keys: Self.keys(change), before: settings))
            settings = settings.merging(change)
            launch.settings = settings
            outbox.yield(.set(change))
        case .compact:
            outbox.yield(.compact)
        case .suite(let suite, let force):
            Task { await moveSuite(to: suite, force: force) }
        }
    }

    /// An event read while `set` replies are due. The CLI answers a `set`
    /// line before it reads the next, one notice per setting in order --
    /// `<what> -- from the next turn`, or `set <key>: <why>` for a value it
    /// refused by name -- or one `set: <why>` for a line it refused whole
    /// (machine-mode.md -> The session's own doors). A refused value is put
    /// back: the session never took it, so neither the settings shown nor a
    /// relaunch's flags carry it. Once a turn's events begin, every reply is in.
    private func heard(_ event: ProtocolEvent) {
        guard !setsSent.isEmpty else { return }
        if event.turn != nil {
            setsSent = []
            return
        }
        guard case .notice(let text) = event.kind, var line = setsSent.first else { return }
        if text.hasPrefix("set: ") {
            setsSent.removeFirst()
            line.keys.forEach { putBack($0, from: line.before) }
            return
        }
        let refused = line.keys.first { text.hasPrefix("set \($0): ") }
        if let refused {
            line.keys.removeAll { $0 == refused }
        } else if text.hasSuffix(" -- from the next turn"), !line.keys.isEmpty {
            line.keys.removeFirst()
        } else {
            // A warning beside a reply, or a line of something else.
            return
        }
        if line.keys.isEmpty { setsSent.removeFirst() } else { setsSent[0] = line }
        if let refused { putBack(refused, from: line.before) }
    }

    /// The setting `key` as it was in `before`: on the session's settings,
    /// unless a later `set` still to be answered moves it too -- then that
    /// line's reply decides, from this value.
    private func putBack(_ key: String, from before: RunSettings) {
        if let later = setsSent.firstIndex(where: { $0.keys.contains(key) }) {
            setsSent[later].before = setsSent[later].before.taking(key, from: before)
        } else {
            settings = settings.taking(key, from: before)
            launch.settings = settings
        }
    }

    /// The settings `change` moves, in the order the CLI applies and answers
    /// them: the model first (`DriverLine.set`'s order).
    static func keys(_ change: RunSettings) -> [String] {
        [
            change.model.map { _ in "model" }, change.system.map { _ in "system" }, change.think.map { _ in "think" },
            change.effort.map { _ in "effort" }, change.temperature.map { _ in "temperature" },
        ].compactMap { $0 }
    }

    nonisolated static func words(_ settings: RunSettings) -> String {
        var parts: [String] = []
        if let model = settings.model { parts.append("model \(model)") }
        if let think = settings.think { parts.append("thinking \(think)") }
        if let effort = settings.effort { parts.append("effort \(effort)") }
        if settings.system != nil { parts.append("a new system prompt") }
        if let temperature = settings.temperature { parts.append("temperature \(temperature.formatted())") }
        return parts.joined(separator: ", ")
    }

    /// The context meter: the last finished turn's input tokens against the
    /// window.
    public var meter: ContextMeter {
        var used: Int?
        for item in transcript.items.reversed() {
            if case .answer(let answer) = item.content, answer.finished, let usage = answer.usage {
                used = usage.inputTokens
                break
            }
        }
        return ContextMeter(used: used, window: contextWindow)
    }

    // MARK: - Slash commands and mentions

    /// The commands the draft's `/` names, those this build can carry out.
    public var slashSuggestions: [SlashCommand] {
        guard draft.hasPrefix("/"), !draft.contains(" ") else { return [] }
        let typed = draft.lowercased()
        return SlashCommand.all.filter { $0.name.hasPrefix(typed) && available($0) }
    }

    /// Whether a command has what it needs now: `/compact` and `/detach` the
    /// 52d lines, `/stop` a turn in flight, `/rename` and `/delete` a saved
    /// conversation, `/play` an `execute` session.
    public func available(_ command: SlashCommand) -> Bool {
        switch command.act {
        case .play: isExecute
        case .compact: canCompact && outbox != nil
        case .detachAll: canDetach && !attachments.isEmpty
        case .stop: canCancel
        case .library(.rename), .library(.delete): savedChatID != nil && privateMode == nil
        case .library(.chooseSuite): canSwitchSuite
        default: true
        }
    }

    /// Runs a slash command: the draft is cleared, the act done or handed on.
    public func run(_ command: SlashCommand) {
        guard available(command) else { return }
        if command.act == .play {
            // The line is the turn: `/play <symphony> <input>`, sent as typed.
            draft = "/play "
            return
        }
        draft = ""
        switch command.act {
        case .library(let action): onAction?(action)
        case .present(let what): presenting = what
        case .compact: compact()
        case .detachAll: attachments.forEach(detach)
        case .stop: cancel()
        case .play: break
        }
    }

    /// The symphonies `/play ` offers for the name being typed after it.
    public var playSuggestions: [PlayChoice] {
        guard isExecute, draft.hasPrefix("/play ") else { return [] }
        let typed = draft.dropFirst("/play ".count)
        guard !typed.contains(" ") else { return [] }
        return plays.filter { $0.name.hasPrefix(typed) }
    }

    /// Completes the `/play` line with the symphony `name`; its input follows.
    public func complete(play name: String) {
        guard isExecute, draft.hasPrefix("/play ") else { return }
        draft = "/play \(name) "
    }

    /// The paths `@` offers for what is typed after it.
    public var mentionSuggestions: [String] {
        guard let typed = Mentions.typing(in: draft) else { return [] }
        return Mentions.candidates(for: typed, in: folder)
    }

    /// Completes the `@` mention being typed with `path`.
    public func complete(mention path: String) {
        guard let typed = Mentions.typing(in: draft) else { return }
        draft = String(draft.dropLast(typed.count)) + path + (path.hasSuffix("/") ? "" : " ")
    }

    /// Answers the question or permission card `id`: one answer per item, in
    /// order -- only while it stands. A card answered already, or closed by
    /// its turn's end, takes none, and no `answer` line is written: the CLI
    /// would drop it, or read it as the answer to a later question.
    public func answer(_ id: Int, with answers: [String]) {
        guard let outbox, !answers.isEmpty, transcript.answered(id, with: answers) else { return }
        for answer in answers {
            outbox.yield(.answer(answer))
        }
    }

    /// The person's answer to the grant sheet (GUI 7b): Allow keeps the
    /// grant and offers the folder, Not now offers nothing. A folder that can
    /// never be granted is never allowed, whatever was pressed. The sheet
    /// hands the ask it showed (M20): an answer to an ask no longer standing
    /// does nothing.
    public func decideGrant(_ ask: GrantRequest, allow: Bool) async {
        guard grantRequest == ask else { return }
        grantRequest = nil
        guard let asking = session as? any GrantAsking else { return }
        _ = await asking.decideGrant(allow: allow && ask.refusal == nil)
    }

    /// Stops the turn in flight through the protocol: it ends in its own
    /// result, and the session goes on.
    public func cancel() {
        guard canCancel, let outbox else { return }
        transcript.cancelling()
        outbox.yield(.cancel)
    }

    // MARK: - What the window says

    /// The session's state, in a few words.
    public var statusText: String {
        switch connection {
        case .idle, .locating: return "Starting"
        case .missing: return "Apogee not found"
        case .connected: break
        }
        return switch transcript.status {
        case .connecting: "Starting apogee"
        case .paused: "Paused"
        case .ready: "Ready"
        case .thinking: "Thinking"
        case .working: "Working"
        case .answering: "Answering"
        case .waiting: "Waiting for you"
        case .stopping: "Stopping"
        case .restarting: "Restarting"
        case .ended: transcript.launchRefusal == nil ? "Session ended" : "Refused at launch"
        }
    }

    /// What the input says while it is not the user's.
    public var inputPrompt: String {
        switch transcript.status {
        case .waiting: "Answer the question above"
        case .restarting: "The session is restarting"
        case .ended: transcript.launchRefusal == nil ? "The session has ended" : "apogee refused to start this session"
        case .connecting, .paused: "Starting apogee"
        default: "Message Apogee"
        }
    }
}

extension RunSettings {
    /// `self` with the setting `key` as `other` has it.
    fileprivate func taking(_ key: String, from other: RunSettings) -> RunSettings {
        var taken = self
        switch key {
        case "model": taken.model = other.model
        case "system": taken.system = other.system
        case "think": taken.think = other.think
        case "effort": taken.effort = other.effort
        case "temperature": taken.temperature = other.temperature
        default: break
        }
        return taken
    }
}
