import BusinessJobs
import DataProtocol
import Foundation
import InfrastructureProcess
import Synchronization

/// One driven `apogee` session: the child, its event stream, and the lines
/// written back to it.
///
/// Started, it spawns the child, writes the optional `hello` first, and reads
/// every stdout line into a `ProtocolEvent` delivered on `events`, in order,
/// with `.ended` last -- why it ended, and the child's stderr tail when that
/// was a failure. Stopping a turn is the protocol's `cancel` line; stopping
/// the session closes the child's input first and terminates it -- its whole
/// process group -- only when it will not go (`stop(grace:)`). Started with
/// a children registry, it is listed there from its spawn to its end, as
/// `Session: <model>` once the session has said its model (GUI 4c) -- and,
/// once an answer says another model answered it, that one (GUI M10).
public actor MachineSession {
    /// Everything the session says, in order, `.ended` last.
    public nonisolated let events: AsyncStream<SessionEvent>
    /// The child's process id, while there is a child: what the monitor reads
    /// its memory by.
    public nonisolated let processIdentifier: Int32?
    private let continuation: AsyncStream<SessionEvent>.Continuation
    private let child: (any RunningChild)?

    /// Where the session stands, from its events.
    public private(set) var tracker = TurnTracker()
    /// The `session` event's facts, once it has arrived.
    public private(set) var info: SessionInfo?

    private var inputClosed = false
    private var stopping = false
    /// Its SIGTERM has been sent: by the stop at its deadline, or by a caller
    /// giving up before it (`terminateNow()`). Sent once.
    private var terminated = false
    private var refusedVersion: Int?
    private var ended = false
    /// Its place in the children registry, from its spawn until its end.
    private nonisolated let registration = Mutex<ChildRegistry.Registration?>(nil)
    /// The model its registry place names: the one the `session` event
    /// named, then each one a `result` says answered.
    private var labelled: String?
    /// Who waits for the `session` event (`sessionInfo()`).
    private var infoWaiters: [CheckedContinuation<SessionInfo?, Never>] = []

    /// What the registry shows a session as before it has said its model.
    static let startingLabel = "Session: starting"

    /// Spawns `command` and begins reading it. A child that will not start is
    /// a session that ends at once, `couldNotStart`, with the reason.
    public static func start(spawner: any ChildSpawner, command: ChildCommand, hello: DriverLine?) -> MachineSession {
        start(spawner: spawner, command: command, hello: hello, registry: nil)
    }

    /// Spawns `command` and begins reading it, listed in `registry` until it
    /// ends.
    public static func start(
        spawner: any ChildSpawner, command: ChildCommand, hello: DriverLine?, registry: ChildRegistry?
    ) -> MachineSession {
        let session: MachineSession
        do {
            let child = try spawner.spawn(command)
            if let hello {
                try? child.write(Data((hello.encoded + "\n").utf8))
            }
            session = MachineSession(child: child)
            if let registry {
                let registered = registry.register(
                    kind: .session, label: startingLabel, processIdentifier: child.processIdentifier
                ) { [weak session] grace in await session?.stop(grace: grace) }
                session.registration.withLock { $0 = registered }
            }
        } catch {
            session = MachineSession(child: nil)
            session.continuation.yield(
                .ended(SessionEnd(reason: .couldNotStart, exit: nil, stderrTail: BoundedTail(), detail: "\(error)")))
            session.continuation.finish()
            return session
        }
        Task { await session.pump() }
        return session
    }

    private init(child: (any RunningChild)?) {
        (events, continuation) = AsyncStream.makeStream(of: SessionEvent.self)
        self.child = child
        processIdentifier = child?.processIdentifier
    }

    // MARK: - Reading

    private func pump() async {
        guard let child else { return }
        for await line in child.lines {
            receive(EventDecoder.decode(line: line))
        }
        let exit = await child.waitForExit()
        finish(exit: exit, tail: child.stderrTail)
    }

    private func receive(_ event: ProtocolEvent) {
        guard !ended, refusedVersion == nil else { return }
        if case .session(let session) = event.kind {
            guard MachineProtocol.understands(protocolVersion: session.protocolVersion) else {
                // An existing event's meaning has changed: refuse the stream
                // rather than misread it.
                refusedVersion = session.protocolVersion
                stopping = true
                child?.closeInput()
                child?.terminate()
                return
            }
            info = session
            relabel(session.model)
            let waiters = infoWaiters
            infoWaiters = []
            for waiter in waiters { waiter.resume(returning: session) }
        }
        if case .result(let result) = event.kind, let answered = result.model, !answered.isEmpty {
            // The CLI's word for the model that answered: a switch by `set`
            // takes effect from the next turn, and its answer says so (GUI M10).
            relabel(answered)
        }
        tracker.apply(event)
        continuation.yield(.event(event))
    }

    /// Shows its place in the registry as `Session: <model>`, unless it
    /// already says so.
    private func relabel(_ model: String) {
        guard model != labelled else { return }
        labelled = model
        registration.withLock { $0?.relabel("Session: \(model)") }
    }

    private func finish(exit: ChildExit, tail: BoundedTail) {
        guard !ended else { return }
        ended = true
        let waiters = infoWaiters
        infoWaiters = []
        for waiter in waiters { waiter.resume(returning: info) }
        registration.withLock { registration in
            registration?.leave()
            registration = nil
        }
        tracker.end()
        let reason: SessionEnd.Reason =
            if let refusedVersion { .unsupportedProtocol(refusedVersion) }
            else if stopping { .stopped }
            else if inputClosed && exit.succeeded { .finished }
            else { .failed }
        continuation.yield(.ended(SessionEnd(reason: reason, exit: exit, stderrTail: tail)))
        continuation.finish()
    }

    // MARK: - Writing

    /// Sends a turn. Returns its number -- provisional when sent before the
    /// `session` event, which may renumber it.
    @discardableResult
    public func send(user text: String) throws -> Int {
        try write(.user(text))
        return tracker.sent()
    }

    /// Sends a turn held to `schema`, a JSON Schema (draft-07) its answer
    /// must satisfy (the CLI's 59h): its `result` carries the verdict
    /// (`TurnResult.verdict`). Refused, nothing sent, when the session said
    /// it takes no schema -- a binary before 59h, `KitUnavailable` naming the
    /// date it needs. Sent before the `session` event, the child judges it.
    @discardableResult
    public func send(user text: String, schema: JSONValue) throws -> Int {
        if let capabilities = info?.capabilities, !capabilities.structuredOutput {
            throw KitUnavailable(feature: .structuredOutput, binarySchema: capabilities.schema)
        }
        try write(.user(text, schema: schema))
        return tracker.sent()
    }

    /// The `session` event's facts, waited for: `nil` when the session ended
    /// before saying them.
    public func sessionInfo() async -> SessionInfo? {
        if let info { return info }
        if ended { return nil }
        return await withCheckedContinuation { infoWaiters.append($0) }
    }

    /// Answers the standing question's next item; a permission question takes
    /// `yes`, `no`, `session` or `always`.
    public func answer(_ text: String) throws {
        try write(.answer(text))
        tracker.answered()
    }

    /// Attaches a file, folder or glob, relative to the child's working directory.
    public func attach(path: String, graph: String? = nil) throws {
        try write(.attach(path: path, graph: graph))
    }

    /// Detaches what was attached under `path` (the CLI's 52d).
    public func detach(path: String) throws {
        try write(.detach(path: path))
    }

    /// Moves the run settings from the next turn (52d); each said in a notice.
    public func set(_ settings: RunSettings) throws {
        try write(.set(settings))
    }

    /// Compacts the conversation now (52d).
    public func compact() throws {
        try write(.compact)
    }

    /// Writes a device's own line (the CLI's 60b) -- the offer, a call's
    /// progress or its result -- for the relay that offers this Mac's files
    /// to a served session (GUI 7b).
    public func sendDevice(_ line: DriverLine) throws {
        try write(line)
    }

    /// Offers the driver's own tools (the CLI's 60c): their definitions,
    /// each marked `runs: client`; none withdraws them. `ClientToolHost`'s.
    public func offerClientTools(_ definitions: [JSONValue]) throws {
        try write(.clientTools(definitions))
    }

    /// Answers a client tool's call (60c): what the model reads.
    public func answerClientCall(_ callID: String, content: String, isError: Bool) throws {
        try write(.toolResult(callID: callID, content: content, isError: isError))
    }

    /// Stops the turn in flight the protocol's way: it still ends in its one
    /// `result`, `finish_reason: "cancelled"`, and the session goes on. With
    /// no turn in flight the child ignores it.
    public func cancel() throws {
        try write(.cancel)
    }

    /// Ends the session the protocol's way: the child's input closes, and it
    /// saves the conversation and exits.
    public func close() {
        guard !inputClosed else { return }
        inputClosed = true
        child?.closeInput()
    }

    /// Ends the session, escalating only as far as it must: a turn in flight
    /// is cancelled and the input closed; a child still running after `grace`
    /// is terminated -- unless `terminateNow()` already has -- and two seconds
    /// later killed.
    public func stop(grace: Duration = .seconds(5)) async {
        guard let child, !ended else { return }
        if tracker.turnInFlight {
            try? write(.cancel)
        }
        close()
        if await ends(within: grace) { return }
        terminate(child)
        if await ends(within: .seconds(2)) { return }
        child.kill()
    }

    /// The escalation's terminate step, taken now: for a caller that will
    /// wait no longer -- the app quitting once the session's grace has passed
    /// on its own clock, just before this actor's deadline -- so the child,
    /// and its process group, is signalled before the caller goes (GUI 6a).
    /// Its input is closed first, as the stop closes it. A stop in flight
    /// sends no second SIGTERM at its deadline, and still kills two seconds
    /// after it; a child already ended is left alone.
    public func terminateNow() {
        guard let child, !ended else { return }
        close()
        terminate(child)
    }

    /// SIGTERM to the child's group, once: from here on its end is a stop.
    private func terminate(_ child: any RunningChild) {
        stopping = true
        guard !terminated else { return }
        terminated = true
        child.terminate()
    }

    private func ends(within duration: Duration) async -> Bool {
        let deadline = ContinuousClock.now + duration
        while !ended && ContinuousClock.now < deadline {
            try? await Task.sleep(for: .milliseconds(20))
        }
        return ended
    }

    private func write(_ line: DriverLine) throws {
        guard let child, !ended, !inputClosed else { throw SessionError.notRunning }
        do {
            try child.write(Data((line.encoded + "\n").utf8))
        } catch {
            throw SessionError.notRunning
        }
    }
}

/// What a session says: an event of the protocol, or its end.
public enum SessionEvent: Sendable, Equatable {
    case event(ProtocolEvent)
    /// Always the last.
    case ended(SessionEnd)
}

/// Why a session ended, with the child's stderr tail.
public struct SessionEnd: Sendable, Equatable {
    public enum Reason: Sendable, Equatable {
        /// Its input closed, the child saved and exited cleanly.
        case finished
        /// The child ended on its own, or exited badly: the stderr tail says why.
        case failed
        /// It would not go when asked, and was terminated.
        case stopped
        /// The binary would not start; `detail` says why.
        case couldNotStart
        /// The child spoke a `protocol_version` this client does not read.
        case unsupportedProtocol(Int)
    }

    public let reason: Reason
    /// How the child exited; `nil` when it never started.
    public let exit: ChildExit?
    public let stderrTail: BoundedTail
    /// For `couldNotStart`: the system's reason.
    public let detail: String?

    public init(reason: Reason, exit: ChildExit?, stderrTail: BoundedTail, detail: String? = nil) {
        self.reason = reason
        self.exit = exit
        self.stderrTail = stderrTail
        self.detail = detail
    }

    /// One line saying why, the child's own last words included where there are some.
    public var message: String {
        let said = stderrTail.lastLine.map { ": \($0)" } ?? ""
        return switch reason {
        case .finished: "the session ended"
        case .failed: "apogee \(exit.map(\.description) ?? "stopped")\(said)"
        case .stopped: "apogee did not end when asked and was stopped\(said)"
        case .couldNotStart: "apogee could not be started: \(detail ?? "unknown reason")"
        case .unsupportedProtocol(let version):
            "apogee speaks machine-mode protocol \(version); this app reads protocol \(MachineProtocol.version) -- update the app or the CLI"
        }
    }
}

public enum SessionError: Error, Equatable {
    /// The session has ended, or its input is closed.
    case notRunning
}
