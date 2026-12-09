import BusinessJobs
import BusinessSession
import DataProtocol
import Foundation
import InfrastructureProcess
import Synchronization
import Testing

/// Reads a session's events one at a time, as a window would.
struct EventReader {
    private var iterator: AsyncStream<SessionEvent>.Iterator
    private(set) var seen: [SessionEvent] = []

    init(_ session: MachineSession) {
        iterator = session.events.makeAsyncIterator()
    }

    init(_ events: AsyncStream<SessionEvent>) {
        iterator = events.makeAsyncIterator()
    }

    /// Events up to and including the first that `stop` accepts.
    mutating func until(_ stop: (SessionEvent) -> Bool) async -> [SessionEvent] {
        var read: [SessionEvent] = []
        while let event = await iterator.next() {
            read.append(event)
            seen.append(event)
            if stop(event) { break }
        }
        return read
    }

    mutating func untilKind(_ match: (ProtocolEvent.Kind) -> Bool) async -> [SessionEvent] {
        await until { event in
            switch event {
            case .event(let protocolEvent): match(protocolEvent.kind)
            case .ended: true
            }
        }
    }

    mutating func untilEnded() async -> SessionEnd? {
        let read = await until { if case .ended = $0 { true } else { false } }
        if case .ended(let end) = read.last { return end }
        return nil
    }
}

func kinds(_ events: [SessionEvent]) -> [String] {
    events.map { event in
        switch event {
        case .event(let e):
            switch e.kind {
            case .answerDelta: "answer_delta"
            case .unknown(let type): "unknown:\(type)"
            case .unreadable: "unreadable"
            default: e.type
            }
        case .ended(let end): "ended:\(end.reason)"
        }
    }
}

let hello = DriverLine.hello(clientName: "Apogee", clientVersion: "0.2.0", wants: ["tools"])

@Suite("MachineSession", .timeLimit(.minutes(1)))
struct MachineSessionTests {
    @Test("a whole conversation: hello first, the events in order, the question answered, a clean end")
    func conversation() async throws {
        let fake = try FakeApogee()
        let session = MachineSession.start(spawner: ProcessSpawner(), command: fake.command(.conversation), hello: hello)
        var reader = EventReader(session)

        _ = await reader.untilKind { if case .session = $0 { true } else { false } }
        #expect(await session.tracker.phase == .idle)
        #expect(await session.info?.model == "fake")

        let turn = try await session.send(user: "Write me a note.")
        #expect(turn == 1)
        #expect(await session.tracker.phase == .running(turn: 1))

        let asked = await reader.untilKind { if case .question = $0 { true } else { false } }
        #expect(kinds(asked) == ["thinking", "thinking_delta", "question"])
        #expect(await session.tracker.phase == .asking(turn: 1, unanswered: 1))

        try await session.answer("todo.md")
        #expect(await session.tracker.phase == .running(turn: 1))
        let answered = await reader.untilKind { if case .result = $0 { true } else { false } }
        #expect(kinds(answered) == ["tool_status", "answer_start"] + Array(repeating: "answer_delta", count: 5) + ["answer_end", "result"])
        let streamed = answered.compactMap { event -> String? in
            if case .event(let e) = event, case .answerDelta(let text) = e.kind { text } else { nil }
        }.joined()
        guard case .event(let last) = answered.last, case .result(let result) = last.kind else {
            Issue.record("no result")
            return
        }
        #expect(streamed == "You chose todo.md")
        #expect(result.text == streamed)
        #expect(result.usage == Usage(inputTokens: 12, outputTokens: 3))
        #expect(await session.tracker.phase == .idle)

        await session.close()
        let end = await reader.untilEnded()
        #expect(end?.reason == .finished)
        #expect(end?.exit?.succeeded == true)
        #expect(await session.tracker.phase == .over)
        // stderr never reaches the events; it is kept as the tail.
        #expect(end?.stderrTail.lastLine == "[fake] started")

        #expect(fake.received == [
            #"{"type":"hello","client":{"name":"Apogee","version":"0.2.0"},"wants":["tools"]}"#,
            #"{"type":"user","text":"Write me a note."}"#,
            #"{"type":"answer","text":"todo.md"}"#,
        ])
    }

    @Test("cancel reaches a turn in flight through the protocol, and the session goes on")
    func cancelMidStream() async throws {
        let fake = try FakeApogee()
        let session = MachineSession.start(spawner: ProcessSpawner(), command: fake.command(.slow), hello: nil)
        var reader = EventReader(session)
        _ = await reader.untilKind { if case .session = $0 { true } else { false } }
        try await session.send(user: "Tell me a long story.")
        _ = await reader.untilKind { if case .answerDelta = $0 { true } else { false } }
        #expect(await session.tracker.turnInFlight)

        try await session.cancel()
        let rest = await reader.untilKind { if case .result = $0 { true } else { false } }
        guard case .event(let last) = rest.last, case .result(let result) = last.kind else {
            Issue.record("the cancelled turn did not end in a result: \(kinds(rest))")
            return
        }
        #expect(result.wasCancelled)
        #expect(result.text.hasPrefix("chunk0 "))
        #expect(await session.tracker.phase == .idle)

        // The same child answers the next turn: nothing was terminated.
        let next = try await session.send(user: "and now?")
        #expect(next == 2)
        let echoed = await reader.untilKind { if case .result = $0 { true } else { false } }
        guard case .event(let again) = echoed.last, case .result(let second) = again.kind else {
            Issue.record("no second result")
            return
        }
        #expect(second.text == "echo: and now?")
        #expect(fake.received.contains(#"{"type":"cancel"}"#))

        await session.close()
        #expect(await reader.untilEnded()?.reason == .finished)
    }

    @Test("a child that dies mid-turn ends the session failed, its stderr tail riding the failure")
    func dyingChild() async throws {
        let fake = try FakeApogee()
        let session = MachineSession.start(spawner: ProcessSpawner(), command: fake.command(.dies), hello: hello)
        var reader = EventReader(session)
        try await session.send(user: "hello?")
        let end = try #require(await reader.untilEnded())
        #expect(end.reason == .failed)
        #expect(end.exit == ChildExit(reason: .exited, status: 2))
        #expect(end.stderrTail.lastLine == "fatal: the model went away")
        #expect(end.message == "apogee exited with status 2: fatal: the model went away")
        await #expect(throws: SessionError.notRunning) { try await session.send(user: "again") }
    }

    @Test("unknown events, unknown fields and an unreadable line flow through, and the turn completes")
    func tolerance() async throws {
        let fake = try FakeApogee()
        let session = MachineSession.start(spawner: ProcessSpawner(), command: fake.command(.unknown), hello: nil)
        var reader = EventReader(session)
        let opened = await reader.untilKind { if case .session = $0 { true } else { false } }
        guard case .event(let sessionEvent) = opened.last else {
            Issue.record("no session event")
            return
        }
        #expect(sessionEvent.fields["future_field"] == .object(["nested": .bool(true)]))

        try await session.send(user: "anything new?")
        let turn = await reader.untilKind { if case .result = $0 { true } else { false } }
        #expect(kinds(turn) == ["unknown:hologram", "unreadable", "answer_start", "answer_delta", "answer_end", "result"])
        if case .event(let start) = turn[2] {
            #expect(start.fields["glow"] == .bool(true))
        }
        await session.close()
        #expect(await reader.untilEnded()?.reason == .finished)
    }

    @Test("a stream announcing another protocol version is refused, never misread")
    func otherProtocol() async throws {
        let fake = try FakeApogee()
        let session = MachineSession.start(spawner: ProcessSpawner(), command: fake.command(.protocol2), hello: nil)
        var reader = EventReader(session)
        let all = await reader.until { _ in false }
        #expect(kinds(all) == ["ended:unsupportedProtocol(2)"])
        guard case .ended(let end) = all.last else { return }
        #expect(end.message.contains("protocol 2"))
    }

    @Test("stop closes the input first, terminates only after the grace, and kills what will not go")
    func stopEscalates() async throws {
        let fake = try FakeApogee()
        let session = MachineSession.start(spawner: ProcessSpawner(), command: fake.command(.stubborn), hello: nil)
        var reader = EventReader(session)
        _ = await reader.untilKind { if case .session = $0 { true } else { false } }
        let started = ContinuousClock.now
        await session.stop(grace: .milliseconds(300))
        let end = try #require(await reader.untilEnded())
        #expect(end.reason == .stopped)
        #expect(end.exit == ChildExit(reason: .signalled, status: SIGKILL))
        #expect(ContinuousClock.now - started >= .milliseconds(300))
    }

    @Test("6a: terminateNow takes the stop's terminate step at once, long before its own deadline -- one SIGTERM, the stop ending with the child")
    func terminateNowSignalsAtOnce() async throws {
        let child = StubbornChild(endsOn: "terminate")
        let session = MachineSession.start(spawner: StubbornSpawner(child: child), command: child.command, hello: nil)
        var reader = EventReader(session)
        child.say(#"{"type":"session","protocol_version":1,"model":"local","next_turn":1}"#)
        _ = await reader.untilKind { if case .session = $0 { true } else { false } }
        let started = ContinuousClock.now
        let stopping = Task { await session.stop(grace: .seconds(30)) }
        while !child.asked.contains("closeInput") { try await Task.sleep(for: .milliseconds(5)) }
        #expect(child.asked == ["closeInput"], "EOF first: the child ignores it")
        await session.terminateNow()
        #expect(child.asked == ["closeInput", "terminate"], "the SIGTERM sent now, not at the stop's deadline")
        await stopping.value
        #expect(ContinuousClock.now - started < .seconds(5), "the stop ended with the child, long before its 30 s")
        #expect(child.asked == ["closeInput", "terminate"], "no second SIGTERM, no kill")
        #expect(try #require(await reader.untilEnded()).reason == .stopped)
        await session.terminateNow()
        #expect(child.asked == ["closeInput", "terminate"], "an ended child is left alone")
    }

    @Test("6a: a child that ignores the early SIGTERM too is still killed by the stop, two seconds after its own deadline -- and sent no second SIGTERM")
    func earlySignalThenTheKill() async throws {
        let child = StubbornChild(endsOn: "kill")
        let session = MachineSession.start(spawner: StubbornSpawner(child: child), command: child.command, hello: nil)
        var reader = EventReader(session)
        child.say(#"{"type":"session","protocol_version":1,"model":"local","next_turn":1}"#)
        _ = await reader.untilKind { if case .session = $0 { true } else { false } }
        let stopping = Task { await session.stop(grace: .milliseconds(100)) }
        await session.terminateNow()
        await stopping.value
        #expect(child.asked == ["closeInput", "terminate", "kill"])
        #expect(try #require(await reader.untilEnded()).reason == .stopped)
    }

    @Test("a session whose binary will not start ends at once, saying why")
    func couldNotStart() async throws {
        let session = MachineSession.start(
            spawner: ProcessSpawner(), command: ChildCommand(executable: URL(fileURLWithPath: "/nonexistent/apogee")),
            hello: hello)
        var reader = EventReader(session)
        let end = try #require(await reader.untilEnded())
        #expect(end.reason == .couldNotStart)
        #expect(end.exit == nil)
        #expect(end.message.hasPrefix("apogee could not be started: /nonexistent/apogee could not be started"))
        #expect(reader.seen.count == 1)
    }
}

/// 4c: the session's child is listed with every job's, as `Session: <model>`
/// once it has said its model, and leaves at its end.
@Suite("MachineSession in the children registry", .timeLimit(.minutes(1)))
struct MachineSessionRegistryTests {
    @Test("a session's child is listed from its spawn, renamed by its model, and gone at its end")
    func listed() async throws {
        let fake = try FakeApogee()
        let registry = ChildRegistry()
        let session = MachineSession.start(
            spawner: ProcessSpawner(), command: fake.command(.conversation), hello: hello, registry: registry)
        #expect(registry.children.map(\.kind) == [.session])
        #expect(registry.children.first?.processIdentifier == session.processIdentifier)
        var reader = EventReader(session)
        let opened = await reader.untilKind { if case .session = $0 { true } else { false } }
        guard case .event(let event) = opened.last, case .session(let info) = event.kind else {
            Issue.record("no session event")
            return
        }
        #expect(registry.children.map(\.label) == ["Session: \(info.model)"])
        await session.close()
        _ = await reader.untilEnded()
        #expect(registry.children.isEmpty)
    }

    @Test("the client lists each session it starts in its registry, and a client without one lists none")
    func clientLists() async throws {
        let fake = try FakeApogee()
        let registry = ChildRegistry()
        let listing = ApogeeClient(
            identity: ClientIdentity(name: "Apogee", version: "test"), spawner: ProcessSpawner(), binaryOverride: { nil },
            home: fake.directory, children: registry)
        let session = listing.startChat(binary: fake.executable, environment: ["FAKE_SCENARIO": "conversation"])
        #expect(registry.children.count == 1)
        await session.stop(grace: .seconds(2))
        var reader = EventReader(session)
        _ = await reader.untilEnded()
        #expect(registry.children.isEmpty)
    }
}

/// A child that ignores cancel and end of input: it ends only on the signal
/// it is told to, `terminate` or `kill`, and records each step asked of it,
/// in order. Its stdout is what the test has it say.
final class StubbornChild: RunningChild, @unchecked Sendable {
    let lines: AsyncStream<String>
    private let continuation: AsyncStream<String>.Continuation
    private let endsOn: String
    private let log = Mutex<[String]>([])
    private let exit = Mutex<(code: ChildExit?, waiting: [CheckedContinuation<ChildExit, Never>])>((nil, []))

    init(endsOn: String) {
        self.endsOn = endsOn
        (lines, continuation) = AsyncStream.makeStream(of: String.self)
    }

    let command = ChildCommand(executable: URL(fileURLWithPath: "/nonexistent/stubborn-apogee"))

    var asked: [String] { log.withLock { $0 } }

    func say(_ line: String) { continuation.yield(line) }

    var stderrTail: BoundedTail { BoundedTail() }
    var processIdentifier: Int32? { 4343 }
    func write(_ data: Data) throws {}
    func closeInput() { log.withLock { $0.append("closeInput") } }
    func interrupt() { log.withLock { $0.append("interrupt") } }
    func terminate() { signalled("terminate", SIGTERM) }
    func kill() { signalled("kill", SIGKILL) }

    private func signalled(_ step: String, _ signal: Int32) {
        log.withLock { $0.append(step) }
        guard step == endsOn else { return }
        let waiting = exit.withLock { state -> [CheckedContinuation<ChildExit, Never>] in
            state.code = ChildExit(reason: .signalled, status: signal)
            defer { state.waiting = [] }
            return state.waiting
        }
        continuation.finish()
        waiting.forEach { $0.resume(returning: ChildExit(reason: .signalled, status: signal)) }
    }

    func waitForExit() async -> ChildExit {
        await withCheckedContinuation { (waiting: CheckedContinuation<ChildExit, Never>) in
            let code = exit.withLock { state -> ChildExit? in
                if let code = state.code { return code }
                state.waiting.append(waiting)
                return nil
            }
            if let code { waiting.resume(returning: code) }
        }
    }
}

/// Hands out the one stubborn child.
struct StubbornSpawner: ChildSpawner {
    let child: StubbornChild
    func spawn(_ command: ChildCommand) throws -> any RunningChild { child }
}
