import Foundation
import InfrastructureProcess
import Synchronization

/// How hard a dropped connection is tried again before the run is said to
/// be `disconnected` (GUI 7a).
public struct ReconnectPolicy: Sendable, Equatable {
    /// Tries after the drop.
    public let attempts: Int
    /// The wait before each, doubled each time.
    public let delay: Duration

    public init(attempts: Int = 5, delay: Duration = .milliseconds(500)) {
        self.attempts = attempts
        self.delay = delay
    }

    /// The app's: five tries over about fifteen seconds.
    public static let app = ReconnectPolicy()
}

/// What one remote run is, read from the arguments its caller would have
/// handed `apogee` (GUI 7a): a session over the machine WebSocket (the CLI's
/// 59b), or a command or a job through the command door (59d).
enum RemotePlan: Equatable {
    /// `chat` or `execute` in stream-json: `connect` is the `net_connect`
    /// line's fields; `settings` a `set` line's, for what the launch flags
    /// moved that `net_connect` does not take.
    case session(connect: [String: JSONScalar], settings: [String: JSONScalar])
    /// A one-shot command: `POST /v1/harness/run`.
    case run(argv: [String])
    /// A long command: `POST /v1/harness/jobs`, then its events.
    case job(argv: [String])
    /// `task attach` (GUI 7c, the CLI's 59e): a served task followed over
    /// the machine connection with `net_attach`, from `after`.
    case attach(taskID: String, after: Int)

    /// The flags a session's launch carries that `net_connect` takes.
    static func plan(arguments: [String], framesErrors: Bool) throws(RemotePlanRefusal) -> RemotePlan {
        if arguments.starts(with: ["task", "attach"]), let attach = attachPlan(Array(arguments.dropFirst(2))) {
            return attach
        }
        guard let verb = arguments.first, ["chat", "execute"].contains(verb), arguments.contains("--input-format") else {
            return framesErrors ? .job(argv: arguments) : .run(argv: arguments)
        }
        var connect: [String: JSONScalar] = ["session": .string("new"), "command": .string(verb)]
        var settings: [String: JSONScalar] = [:]
        var resume: String?
        var index = 1
        func value() throws(RemotePlanRefusal) -> String {
            index += 1
            guard index < arguments.count else { throw RemotePlanRefusal(flag: arguments[index - 1]) }
            return arguments[index]
        }
        while index < arguments.count {
            let flag = arguments[index]
            switch flag {
            case "--output-format", "--input-format": _ = try value()
            case "--tools": break
            case "-m": settings["model"] = .string(try value())
            case "--suite": connect["suite"] = .string(try value())
            case "--private": connect["private"] = .bool(true)
            case "--resume": resume = try value()
            case "-s": settings["system"] = .string(try value())
            case "--think": settings["think"] = .string(try value())
            case "--effort": settings["effort"] = .string(try value())
            case "-t": settings["temperature"] = .string(try value())
            default: throw RemotePlanRefusal(flag: flag)
            }
            index += 1
        }
        if let resume {
            // A saved chat is resumed as it was; what the launch moves, the
            // `set` line moves after.
            connect = ["session": .string(resume)]
        } else if case .string(let model)? = settings.removeValue(forKey: "model") {
            connect["model"] = .string(model)
        }
        return .session(connect: connect, settings: settings)
    }
}

extension RemotePlan {
    /// `task attach [--after N] [--output-format stream-json] [--] <id>`'s
    /// words after the verb, as a follow; `nil` without a task named, which
    /// the command door then answers in its own words.
    static func attachPlan(_ words: [String]) -> RemotePlan? {
        var after = 0
        var id: String?
        var index = 0
        var options = true
        while index < words.count {
            let word = words[index]
            if options && word == "--" {
                options = false
            } else if options && (word == "--after" || word == "--output-format") {
                index += 1
                if word == "--after", index < words.count { after = Int(words[index]) ?? 0 }
            } else if options && word.hasPrefix("--after=") {
                after = Int(word.dropFirst("--after=".count)) ?? 0
            } else if !options || !word.hasPrefix("-") {
                id = word
            }
            index += 1
        }
        return id.map { .attach(taskID: $0, after: after) }
    }
}

/// A launch flag the network session does not carry yet.
struct RemotePlanRefusal: Error {
    let flag: String
}

/// A JSON scalar, as the lines this module writes hold them.
enum JSONScalar: Equatable, Sendable {
    case string(String)
    case bool(Bool)
    case int(Int)

    var any: Any {
        switch self {
        case .string(let value): value
        case .bool(let value): value
        case .int(let value): value
        }
    }
}

/// A run carried over a connection to a paired server, as the process seam
/// has a child (GUI 7a): `lines` are what the run writes, `write` and
/// `closeInput` its input, `interrupt` the protocol's cancel or the door's
/// interrupt, and its end `exited`, `signalled` -- or `disconnected`, when
/// the connection was lost and could not be had back.
///
/// - **A session** is the machine WebSocket. Each line written carries a
///   `line_id`, so a resend after a reconnect is never acted on twice. A drop
///   is not an end: the session runs on at the server, so the child connects
///   again and attaches after the last `seq` it read (`net_connect` with
///   `after`), resending what it sent since the last event it read.
///   `closeInput` is `net_end`, which ends the session; `terminate` and
///   `kill` leave it running there (`net_leave`).
/// - **A command** waits for its input to close, then runs through the door
///   and answers its stdout as lines and its stderr tail.
/// - **A job** starts when its input closes, then follows its events from a
///   cursor, reattaching after a drop the same way; Stop is the door's
///   interrupt.
///
/// There is no process here, so no process identifier and no group.
public final class RemoteChild: RunningChild, @unchecked Sendable {
    public let lines: AsyncStream<String>
    public let errorLines: AsyncStream<String>?
    private let linesContinuation: AsyncStream<String>.Continuation
    private let errorContinuation: AsyncStream<String>.Continuation?
    private let endpoint: ServerEndpoint
    private let transport: any ConnectionTransport
    private let policy: ReconnectPolicy
    private let plan: RemotePlan
    /// The folder a command or job runs in on the server (GUI 7c): the
    /// command door's `cwd`, read there under a `--workspace`.
    private let cwd: String?
    private let runID = UUID().uuidString.prefix(8).lowercased()

    private struct State {
        var tail = BoundedTail()
        var exit: ChildExit?
        var waiters: [CheckedContinuation<ChildExit, Never>] = []
        var input = Data()
        var inputClosed = false
        var started = false
        var stopped = false
        // A session's.
        var session: String?
        var connected = false
        var lastSeq = 0
        var nextLine = 1
        var queued: [String] = []
        var unsure: [String] = []
        /// What was unsure when the connection dropped: resent, under the
        /// ids it was given, once the session is attached again.
        var resend: [String] = []
        var ending = false
        var leaving = false
        var sentSettings = false
        /// The device's offer last written (the CLI's 60b `tools` line, GUI
        /// 7b), without its id: declared again after a reattach, since the
        /// server withdraws a device's tools when its connection drops. `nil`
        /// once withdrawn.
        var declaration: String?
        // A job's.
        var jobID: String?
        // A served task's follow (GUI 7c): its id, the last log `seq` held.
        var taskID: String?
        var taskSeq: Int?
        var relay = false
        var cancelSent = false
    }

    private let state = Mutex(State())
    private let channel = Mutex<(any MessageChannel)?>(nil)
    private let driver = Mutex<Task<Void, Never>?>(nil)

    public var processIdentifier: Int32? { nil }

    init(
        plan: RemotePlan, endpoint: ServerEndpoint, transport: any ConnectionTransport, policy: ReconnectPolicy, framesErrors: Bool,
        cwd: String? = nil
    ) {
        self.plan = plan
        self.cwd = cwd
        self.endpoint = endpoint
        self.transport = transport
        self.policy = policy
        (lines, linesContinuation) = AsyncStream.makeStream(of: String.self)
        if framesErrors {
            (errorLines, errorContinuation) = { let made = AsyncStream.makeStream(of: String.self); return (made.stream, made.continuation) }()
        } else {
            (errorLines, errorContinuation) = (nil, nil)
        }
        if case .session = plan {
            start { await self.runSession() }
        }
    }

    deinit {
        driver.withLock { $0?.cancel() }
    }

    private func start(_ body: @escaping @Sendable () async -> Void) {
        let begin = state.withLock { state -> Bool in
            defer { state.started = true }
            return !state.started
        }
        guard begin else { return }
        driver.withLock { $0 = Task { await body() } }
    }

    // MARK: - The seam

    public var stderrTail: BoundedTail { state.withLock { $0.tail } }

    public func write(_ data: Data) throws {
        switch plan {
        case .session:
            let texts = String(decoding: data, as: UTF8.self).split(separator: "\n").map(String.init)
            let (closed, ready) = state.withLock { state -> (Bool, [String]) in
                guard !state.inputClosed, state.exit == nil else { return (true, []) }
                var lines: [String] = []
                for text in texts where !text.isEmpty {
                    if let fields = Self.object(text), fields["type"] as? String == "tools" {
                        state.declaration = ((fields["tools"] as? [Any])?.isEmpty ?? true) ? nil : text
                    }
                    lines.append(Self.identified(text, id: "\(runID)-\(state.nextLine)"))
                    state.nextLine += 1
                }
                guard state.connected else {
                    state.queued += lines
                    return (false, [])
                }
                state.unsure += lines
                return (false, lines)
            }
            if closed { throw ChildError.inputClosed }
            send(ready)
        case .run, .job, .attach:
            try state.withLock { state in
                guard !state.inputClosed else { throw ChildError.inputClosed }
                state.input.append(data)
            }
        }
    }

    public func closeInput() {
        let first = state.withLock { state -> Bool in
            defer { state.inputClosed = true }
            return !state.inputClosed
        }
        guard first else { return }
        switch plan {
        case .session:
            let line = state.withLock { state -> String? in
                state.ending = true
                return state.connected ? #"{"type":"net_end"}"# : nil
            }
            if let line { send([line]) }
        case .run(let argv):
            start { await self.runCommand(argv) }
        case .job(let argv):
            start { await self.runJob(argv) }
        case .attach(let id, let after):
            start { await self.followTask(id, after: after) }
        }
    }

    public func interrupt() {
        // A served task is the server's: Stop ends the follow, never the
        // task, which its halt and cancel verbs reach (GUI 7c).
        if following {
            leaveFollow()
            return
        }
        switch plan {
        case .session:
            let line = state.withLock { state -> String? in
                guard state.connected else { return nil }
                defer { state.nextLine += 1 }
                return Self.identified(#"{"type":"cancel"}"#, id: "\(runID)-\(state.nextLine)")
            }
            if let line { send([line]) }
        case .run:
            // A command the door ran as a job is stopped as one.
            if state.withLock({ $0.jobID != nil }) { cancelJob() } else { stopRun() }
        case .job:
            cancelJob()
        case .attach:
            leaveFollow()
        }
    }

    public func terminate() {
        if following {
            leaveFollow()
            return
        }
        switch plan {
        case .session: leave()
        case .run: if state.withLock({ $0.jobID != nil }) { cancelJob() } else { stopRun() }
        case .job: cancelJob()
        case .attach: leaveFollow()
        }
    }

    public func kill() { terminate() }

    public func waitForExit() async -> ChildExit {
        await withCheckedContinuation { waiter in
            let ended = state.withLock { state -> ChildExit? in
                if let exit = state.exit { return exit }
                state.waiters.append(waiter)
                return nil
            }
            if let ended { waiter.resume(returning: ended) }
        }
    }

    // MARK: - Ending

    private func said(_ text: String) {
        state.withLock { $0.tail.append(Data((text.hasSuffix("\n") ? text : text + "\n").utf8)) }
    }

    /// The run is over: its streams finished, its exit answered. Once.
    private func end(_ exit: ChildExit) {
        let waiters = state.withLock { state -> [CheckedContinuation<ChildExit, Never>]? in
            guard state.exit == nil else { return nil }
            state.exit = exit
            state.connected = false
            defer { state.waiters = [] }
            return state.waiters
        }
        guard let waiters else { return }
        linesContinuation.finish()
        errorContinuation?.finish()
        channel.withLock { $0 }?.close()
        waiters.forEach { $0.resume(returning: exit) }
    }

    private var ended: Bool { state.withLock { $0.exit != nil } }

    // MARK: - A session

    private func send(_ texts: [String]) {
        guard !texts.isEmpty, let open = channel.withLock({ $0 }) else { return }
        Task {
            for text in texts { try? await open.send(text) }
        }
    }

    private func leave() {
        let line = state.withLock { state -> String? in
            state.leaving = true
            return state.connected ? #"{"type":"net_leave"}"# : nil
        }
        guard let line, let open = channel.withLock({ $0 }) else {
            end(ChildExit(reason: .signalled, status: SIGTERM))
            return
        }
        Task {
            try? await open.send(line)
            open.close()
        }
    }

    private func connectLine() -> String {
        guard case .session(let connect, _) = plan else { return "" }
        var fields = connect.mapValues(\.any)
        fields["type"] = "net_connect"
        state.withLock { state in
            if let session = state.session {
                fields = ["type": "net_connect", "session": session]
                if state.lastSeq > 0 { fields["after"] = state.lastSeq }
            }
        }
        return Self.serialized(fields)
    }

    private func runSession() async {
        var failures = 0
        var lastReason = ""
        while !ended {
            if failures > 0 {
                guard failures <= policy.attempts else { break }
                try? await Task.sleep(for: policy.delay * (1 << min(failures - 1, 5)))
                if ended || state.withLock({ $0.leaving }) { break }
            }
            let open: any MessageChannel
            do {
                open = try await transport.open("/v1/harness/machine", to: endpoint)
            } catch let error as ConnectionError {
                lastReason = error.description
                if case .wrongPin = error { break }
                if case .notAdmitted = error { break }
                failures += 1
                continue
            } catch {
                lastReason = error.localizedDescription
                failures += 1
                continue
            }
            channel.withLock { $0 = open }
            try? await open.send(connectLine())
            var readAny = false
            for await text in open.messages {
                readAny = true
                read(text, on: open)
                if ended { break }
            }
            channel.withLock { $0 = nil }
            if ended { return }
            let how = await open.end()
            let (ending, leaving) = state.withLock { ($0.ending, $0.leaving) }
            state.withLock { state in
                state.connected = false
                state.resend += state.unsure
                state.unsure = []
            }
            switch how {
            case .closed(let reason) where ending || reason.contains("session ended"):
                end(ChildExit(reason: .exited, status: 0))
                return
            case .closed where leaving:
                end(ChildExit(reason: .signalled, status: SIGTERM))
                return
            case .closed(let reason):
                lastReason = reason.isEmpty ? "the server closed the connection" : reason
            case .dropped(let reason):
                lastReason = reason
            }
            if leaving {
                end(ChildExit(reason: .signalled, status: SIGTERM))
                return
            }
            failures = readAny ? 1 : failures + 1
        }
        guard !ended else { return }
        if state.withLock({ $0.leaving }) {
            end(ChildExit(reason: .signalled, status: SIGTERM))
            return
        }
        said("lost the connection to \(endpoint.authority): \(lastReason)")
        end(ChildExit(reason: .disconnected, status: 0))
    }

    /// One message from the session's connection.
    private func read(_ text: String, on open: any MessageChannel) {
        let object = Self.object(text)
        let type = object?["type"] as? String
        switch type {
        case "net_connected":
            let (resend, queued, set) = state.withLock { state -> ([String], [String], String?) in
                state.connected = true
                let reattached = state.session != nil
                state.session = (object?["session"] as? String) ?? state.session
                var resend = state.resend
                let queued = state.queued
                if reattached, let declaration = state.declaration,
                    !(resend + queued).contains(where: { Self.object($0)?["type"] as? String == "tools" })
                {
                    // The server withdrew this device's tools at the drop.
                    resend.append(Self.identified(declaration, id: "\(runID)-\(state.nextLine)"))
                    state.nextLine += 1
                }
                state.queued = []
                state.resend = []
                state.unsure = resend + queued
                var set: String?
                if case .session(_, let settings) = plan, !settings.isEmpty, !state.sentSettings {
                    var fields = settings.mapValues(\.any)
                    fields["type"] = "set"
                    set = Self.identified(Self.serialized(fields), id: "\(runID)-set")
                    state.sentSettings = true
                }
                return (resend, queued, set)
            }
            let ending = state.withLock { $0.ending }
            send(resend + queued + (set.map { [$0] } ?? []) + (ending ? [#"{"type":"net_end"}"#] : []))
            return
        case "net_refused":
            let reason = (object?["reason"] as? String) ?? "the server refused the session"
            let launching = state.withLock { !$0.connected && $0.lastSeq == 0 }
            said(reason)
            if launching {
                end(ChildExit(reason: .exited, status: 1))
            }
            return
        default:
            break
        }
        if let seq = object?["seq"] as? Int {
            let fresh = state.withLock { state -> Bool in
                guard seq > state.lastSeq else { return false }
                state.lastSeq = seq
                state.unsure = []
                return true
            }
            guard fresh else { return }
        }
        linesContinuation.yield(text)
    }

    // MARK: - A command

    private func runCommand(_ argv: [String]) async {
        var body: [String: Any] = ["argv": argv]
        if let cwd { body["cwd"] = cwd }
        let input = state.withLock { $0.input }
        if !input.isEmpty { body["stdin"] = String(decoding: input, as: UTF8.self) }
        let answer: HTTPAnswer
        do {
            answer = try await transport.request(
                HTTPExchange(method: "POST", path: "/v1/harness/run", body: Self.json(body)), to: endpoint)
        } catch {
            guard !Task.isCancelled else { return }
            said("could not reach \(endpoint.authority): \(Self.words(error))")
            end(ChildExit(reason: .disconnected, status: 0))
            return
        }
        guard !ended else { return }
        if answer.status == 409, answer.errorType == "runs_as_job" {
            await runJob(argv)
            return
        }
        if let task = Self.servedTask(answer) {
            await followTask(task, after: 0)
            return
        }
        guard answer.status == 200, let object = try? JSONSerialization.jsonObject(with: answer.body) as? [String: Any] else {
            said(answer.status == 401 ? ConnectionError.notAdmitted(answer.message).description : answer.message)
            end(ChildExit(reason: .exited, status: 1))
            return
        }
        let stdout = object["stdout"] as? String ?? ""
        var printed = stdout.components(separatedBy: "\n")
        if printed.last == "" { printed.removeLast() }
        printed.forEach { linesContinuation.yield($0) }
        if let tail = object["stderr_tail"] as? String, !tail.isEmpty {
            state.withLock { $0.tail.append(Data(tail.utf8)) }
            tail.split(separator: "\n").forEach { errorContinuation?.yield(String($0)) }
        }
        if object["signal"] is String {
            end(ChildExit(reason: .signalled, status: SIGTERM))
        } else {
            end(ChildExit(reason: .exited, status: Int32(object["exit"] as? Int ?? 1)))
        }
    }

    private func stopRun() {
        guard !ended else { return }
        driver.withLock { $0?.cancel() }
        end(ChildExit(reason: .signalled, status: SIGTERM))
    }

    // MARK: - A job

    private func runJob(_ argv: [String]) async {
        let answer: HTTPAnswer
        var body: [String: Any] = ["argv": argv]
        if let cwd { body["cwd"] = cwd }
        do {
            answer = try await transport.request(
                HTTPExchange(method: "POST", path: "/v1/harness/jobs", body: Self.json(body)), to: endpoint)
        } catch {
            said("could not reach \(endpoint.authority): \(Self.words(error))")
            end(ChildExit(reason: .disconnected, status: 0))
            return
        }
        // `task run` and `task resume`: the server's own task (59e), followed.
        if let task = Self.servedTask(answer) {
            await followTask(task, after: 0)
            return
        }
        guard (200..<300).contains(answer.status),
            let object = try? JSONSerialization.jsonObject(with: answer.body) as? [String: Any],
            let id = object["job_id"] as? String
        else {
            said(answer.status == 401 ? ConnectionError.notAdmitted(answer.message).description : answer.message)
            end(ChildExit(reason: .exited, status: 1))
            return
        }
        let cancelNow = state.withLock { state -> Bool in
            state.jobID = id
            return state.stopped
        }
        if cancelNow { cancelJob() }
        var failures = 0
        var lastReason = ""
        while !ended {
            if failures > 0 {
                guard failures <= policy.attempts else { break }
                try? await Task.sleep(for: policy.delay * (1 << min(failures - 1, 5)))
            }
            let after = state.withLock { $0.lastSeq }
            do {
                let events = try await transport.events(
                    HTTPExchange(method: "GET", path: "/v1/harness/jobs/\(id)/events", query: [URLQueryItem(name: "after", value: String(after))]),
                    to: endpoint)
                var readAny = false
                for try await line in events {
                    readAny = true
                    jobLine(line)
                    if ended { return }
                }
                lastReason = "the job's stream ended before it did"
                failures = readAny ? 1 : failures + 1
            } catch {
                lastReason = Self.words(error)
                if case ConnectionError.notAdmitted = error { break }
                failures += 1
            }
        }
        guard !ended else { return }
        said("lost the connection to \(endpoint.authority): \(lastReason) -- the job runs on at the server")
        end(ChildExit(reason: .disconnected, status: 0))
    }

    /// One line of a job's stream.
    private func jobLine(_ text: String) {
        let object = Self.object(text)
        if let seq = object?["seq"] as? Int {
            let fresh = state.withLock { state -> Bool in
                guard seq > state.lastSeq else { return false }
                state.lastSeq = seq
                return true
            }
            guard fresh else { return }
        }
        switch object?["type"] as? String {
        case "net_exit":
            let tail = object?["stderr_tail"] as? String ?? ""
            if !tail.isEmpty {
                state.withLock { $0.tail.append(Data(tail.utf8)) }
                if !state.withLock({ $0.relay }) {
                    tail.split(separator: "\n").forEach { errorContinuation?.yield(String($0)) }
                }
            }
            if let code = object?["code"] as? Int {
                end(ChildExit(reason: .exited, status: Int32(code)))
            } else if object?["signal"] is String {
                end(ChildExit(reason: .signalled, status: SIGTERM))
            } else {
                end(ChildExit(reason: .exited, status: 1))
            }
        case "job" where object?["relay"] as? Bool == true:
            state.withLock { $0.relay = true }
        case "notice" where state.withLock({ $0.relay }):
            let said = object?["text"] as? String ?? ""
            if said.hasPrefix("apogee ") {
                errorContinuation?.yield(said)
            } else {
                linesContinuation.yield(said)
            }
        case "net_replay_gap":
            break
        default:
            linesContinuation.yield(text)
        }
    }

    // MARK: - A served task (GUI 7c)

    /// Whether the run follows a served task now.
    private var following: Bool { state.withLock { $0.taskID != nil } }

    /// The task a start answered with (`harness.task`, the CLI's 59e).
    static func servedTask(_ answer: HTTPAnswer) -> String? {
        guard (200..<300).contains(answer.status),
            let object = try? JSONSerialization.jsonObject(with: answer.body) as? [String: Any],
            object["object"] as? String == "harness.task"
        else { return nil }
        return object["task_id"] as? String
    }

    /// Follows task `id` over the machine connection with `net_attach`,
    /// from `after`, and again from the last `seq` held after a drop --
    /// bounded as a session's reconnects are. The task outlives the follow:
    /// a connection that cannot be had back ends the run `disconnected`,
    /// the task running on at the server.
    private func followTask(_ id: String, after: Int) async {
        state.withLock { state in
            state.taskID = id
            if state.taskSeq == nil, after > 0 { state.taskSeq = after }
        }
        var failures = 0
        var lastReason = ""
        while !ended {
            if failures > 0 {
                guard failures <= policy.attempts else { break }
                try? await Task.sleep(for: policy.delay * (1 << min(failures - 1, 5)))
            }
            if state.withLock({ $0.leaving }) { break }
            let open: any MessageChannel
            do {
                open = try await transport.open("/v1/harness/machine", to: endpoint)
            } catch let error as ConnectionError {
                lastReason = error.description
                if case .wrongPin = error { break }
                if case .notAdmitted = error { break }
                failures += 1
                continue
            } catch {
                lastReason = error.localizedDescription
                failures += 1
                continue
            }
            channel.withLock { $0 = open }
            let held = state.withLock { $0.taskSeq ?? 0 }
            try? await open.send(Self.serialized(["type": "net_attach", "task_id": id, "after": held]))
            var readAny = false
            for await text in open.messages {
                readAny = true
                followed(text)
                if ended { break }
            }
            channel.withLock { $0 = nil }
            if ended { return }
            if state.withLock({ $0.leaving }) { break }
            switch await open.end() {
            case .closed(let reason) where reason.contains("stream ended"):
                end(ChildExit(reason: .exited, status: 0))
                return
            case .closed(let reason):
                lastReason = reason.isEmpty ? "the server closed the connection" : reason
            case .dropped(let reason):
                lastReason = reason
            }
            failures = readAny ? 1 : failures + 1
        }
        guard !ended else { return }
        if state.withLock({ $0.leaving }) {
            end(ChildExit(reason: .signalled, status: SIGTERM))
            return
        }
        said("lost the connection to \(endpoint.authority): \(lastReason) -- the task runs on at the server")
        end(ChildExit(reason: .disconnected, status: 0))
    }

    /// One line of a followed task: a refusal ends the follow in the
    /// server's words; a line already held is dropped.
    private func followed(_ text: String) {
        let object = Self.object(text)
        if object?["type"] as? String == "net_refused" {
            said((object?["reason"] as? String) ?? "the server refused to follow the task")
            end(ChildExit(reason: .exited, status: 1))
            return
        }
        if let seq = object?["seq"] as? Int {
            let fresh = state.withLock { state -> Bool in
                if let held = state.taskSeq, seq <= held { return false }
                state.taskSeq = seq
                return true
            }
            guard fresh else { return }
        }
        linesContinuation.yield(text)
    }

    /// Stop on a follow: `net_leave`, which stops the follow and touches
    /// nothing of the task.
    private func leaveFollow() {
        state.withLock { $0.leaving = true }
        guard let open = channel.withLock({ $0 }) else {
            if !state.withLock({ $0.started }) || !following { end(ChildExit(reason: .signalled, status: SIGTERM)) }
            return
        }
        Task {
            try? await open.send(#"{"type":"net_leave"}"#)
            open.close()
        }
    }

    private func cancelJob() {
        let id = state.withLock { state -> String? in
            state.stopped = true
            guard let id = state.jobID, !state.cancelSent else { return nil }
            state.cancelSent = true
            return id
        }
        guard let id else {
            // Not started: nothing ran, and nothing will. Started and not yet
            // answered: the start's answer stops it (`runJob`).
            if !state.withLock({ $0.started }) { end(ChildExit(reason: .signalled, status: SIGINT)) }
            return
        }
        Task { _ = try? await transport.request(HTTPExchange(method: "DELETE", path: "/v1/harness/jobs/\(id)"), to: endpoint) }
    }

    // MARK: - JSON

    static func object(_ text: String) -> [String: Any]? {
        guard text.first == "{" else { return nil }
        return (try? JSONSerialization.jsonObject(with: Data(text.utf8))) as? [String: Any]
    }

    static func json(_ fields: [String: Any]) -> Data {
        (try? JSONSerialization.data(withJSONObject: fields, options: [.sortedKeys, .withoutEscapingSlashes])) ?? Data("{}".utf8)
    }

    static func serialized(_ fields: [String: Any]) -> String {
        String(decoding: json(fields), as: UTF8.self)
    }

    /// `text` with a `line_id` -- when it is one JSON object, which every line
    /// the app writes is; any other text goes as it was.
    static func identified(_ text: String, id: String) -> String {
        guard var fields = object(text) else { return text }
        fields["line_id"] = id
        return serialized(fields)
    }

    static func words(_ error: any Error) -> String {
        (error as? ConnectionError)?.description ?? error.localizedDescription
    }
}

/// Starts runs on one paired server (GUI 7a): every child the app would have
/// spawned, carried over the connection instead. It ignores the executable
/// -- the server runs its own binary -- and refuses what a server cannot
/// take: variables set on this Mac's side, and a launch flag a network
/// session does not carry. The working folder is the server's: a session
/// works in the first folder `serve --workspace` names, never a path of this
/// Mac's; a command or job given a folder runs there as the door's `cwd`
/// (GUI 7c) -- a path on the server, which only the Tasks place hands, and
/// the server refuses one outside its workspaces in its own words.
public struct RemoteSpawner: ChildSpawner {
    public let endpoint: ServerEndpoint
    private let transport: any ConnectionTransport
    private let policy: ReconnectPolicy

    public init(endpoint: ServerEndpoint, transport: any ConnectionTransport, policy: ReconnectPolicy = .app) {
        self.endpoint = endpoint
        self.transport = transport
        self.policy = policy
    }

    public func spawn(_ command: ChildCommand) throws -> any RunningChild {
        guard command.environment.isEmpty else {
            throw ChildError.couldNotStart(
                executable: endpoint.authority,
                reason: "it sets variables on this Mac (\(command.environment.keys.sorted().joined(separator: ", "))), which a server does not take")
        }
        let plan: RemotePlan
        do {
            plan = try RemotePlan.plan(arguments: command.arguments, framesErrors: command.framesErrors)
        } catch {
            throw ChildError.couldNotStart(
                executable: endpoint.authority, reason: "\(error.flag) is not carried to a server yet -- use it on This Mac")
        }
        return RemoteChild(
            plan: plan, endpoint: endpoint, transport: transport, policy: policy, framesErrors: command.framesErrors,
            cwd: command.workingDirectory?.path)
    }
}
