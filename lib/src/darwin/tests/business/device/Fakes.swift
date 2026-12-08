import BusinessDevice
import BusinessSession
import DataDiscovery
import DataPreferences
import DataProtocol
import Foundation
import InfrastructureProcess
import Synchronization

/// The recorded device child's own lines (scripts/capture-device-fixture.sh).
func deviceChildLines() throws -> [String] {
    let url = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
        .appendingPathComponent("../../data/protocol/Fixtures/device-child.jsonl")
    return try String(contentsOf: url, encoding: .utf8).split(separator: "\n").map(String.init)
}

/// Waits for `condition`, at most five seconds.
func eventually(_ condition: @Sendable () async -> Bool) async -> Bool {
    let deadline = ContinuousClock.now + .seconds(5)
    while !(await condition()) {
        if ContinuousClock.now > deadline { return false }
        try? await Task.sleep(for: .milliseconds(10))
    }
    return true
}

/// A served session a test speaks for: what it emits, and every line it was
/// asked to write -- a device's lines by their bytes.
final class ServerChat: ChatSession, @unchecked Sendable {
    let events: AsyncStream<SessionEvent>
    private let continuation: AsyncStream<SessionEvent>.Continuation
    private let log = Mutex<[String]>([])

    init() { (events, continuation) = AsyncStream.makeStream(of: SessionEvent.self) }

    var calls: [String] { log.withLock { $0 } }
    /// The device lines written, in order.
    var device: [String] { calls.filter { $0.hasPrefix("{") } }

    func emit(_ line: String) { continuation.yield(.event(EventDecoder.decode(line: line))) }

    func end() {
        continuation.yield(.ended(SessionEnd(reason: .finished, exit: ChildExit(reason: .exited, status: 0), stderrTail: BoundedTail())))
        continuation.finish()
    }

    /// A session event, announcing device tools or not.
    func announce(deviceTools: Bool) {
        emit(#"{"type":"session","protocol_version":1,"model":"actor","next_turn":1,"capabilities":{"events":["session"],"accepts":["user","answer","tools","tool_progress","tool_result"],"tools":true,"ask":true,"schema":"2026-12-05","device_tools":\#(deviceTools)}}"#)
    }

    func request(_ id: String, _ name: String, _ arguments: String, turn: Int = 1) {
        emit(#"{"type":"tool_request","call_id":"\#(id)","device":"laptop","name":"\#(name)","arguments":\#(arguments),"turn":\#(turn)}"#)
    }

    func send(user text: String) async throws -> Int { log.withLock { $0.append("user: \(text)") }; return 1 }
    func answer(_ text: String) async throws { log.withLock { $0.append("answer: \(text)") } }
    func attach(path: String, graph: String?) async throws {}
    func detach(path: String) async throws {}
    func set(_ settings: RunSettings) async throws {}
    func compact() async throws {}
    func cancel() async throws { log.withLock { $0.append("cancel") } }
    func close() async { log.withLock { $0.append("close") } }
    func stop(grace: Duration) async { log.withLock { $0.append("stop") }; end() }
    func terminateNow() async {}
    func sendDevice(_ line: DriverLine) async throws { log.withLock { $0.append(line.encoded) } }
}

/// A starter handing out the next served session.
struct ServerStarter: ChatStarting {
    let chat: ServerChat
    func locateBinary() async -> DiscoveryOutcome { .notFound(skipped: []) }
    func openChat(binary: URL, launch: ChatLaunch) -> any ChatSession { chat }
}

/// The device child, as a test plays it: the lines it says are fed, and
/// everything written to it kept.
final class PlayedDevice: RunningChild, @unchecked Sendable {
    private struct State {
        var written: [String] = []
        var closed = false
        var signals: [String] = []
        var exited = false
        var waiting: [CheckedContinuation<ChildExit, Never>] = []
    }

    let lines: AsyncStream<String>
    private let continuation: AsyncStream<String>.Continuation
    private let state = Mutex(State())
    private let tail: String

    init(stderr: String = "") {
        (lines, continuation) = AsyncStream.makeStream(of: String.self)
        tail = stderr
    }

    var written: [String] { state.withLock { $0.written } }
    var inputClosed: Bool { state.withLock { $0.closed } }
    var signals: [String] { state.withLock { $0.signals } }
    var exited: Bool { state.withLock { $0.exited } }
    private var status: ChildExit { ChildExit(reason: .exited, status: tail.isEmpty ? 0 : 1) }

    func say(_ line: String) { continuation.yield(line) }

    /// It exits, as the real child does at the end of its input.
    func exitNow() {
        let waiting = state.withLock { state -> [CheckedContinuation<ChildExit, Never>] in
            state.exited = true
            defer { state.waiting = [] }
            return state.waiting
        }
        continuation.finish()
        waiting.forEach { $0.resume(returning: status) }
    }

    var stderrTail: BoundedTail {
        var tail = BoundedTail()
        if !self.tail.isEmpty { tail.append(Data((self.tail + "\n").utf8)) }
        return tail
    }
    var processIdentifier: Int32? { 777 }
    func write(_ data: Data) throws {
        try state.withLock { state in
            guard !state.closed else { throw ChildError.inputClosed }
            state.written += String(decoding: data, as: UTF8.self).split(separator: "\n").map(String.init)
        }
    }
    func closeInput() {
        state.withLock { $0.closed = true }
        exitNow()
    }
    func interrupt() { state.withLock { $0.signals.append("INT") } }
    func terminate() { state.withLock { $0.signals.append("TERM") }; exitNow() }
    func kill() { state.withLock { $0.signals.append("KILL") }; exitNow() }
    func waitForExit() async -> ChildExit {
        await withCheckedContinuation { waiter in
            let done = state.withLock { state -> Bool in
                if !state.exited { state.waiting.append(waiter) }
                return state.exited
            }
            if done { waiter.resume(returning: status) }
        }
    }
}

/// Hands out device children and keeps each command it was asked for.
final class DeviceSpawner: ChildSpawner, @unchecked Sendable {
    private let made = Mutex<[(ChildCommand, PlayedDevice)]>([])
    private let stderr: String

    init(stderr: String = "") { self.stderr = stderr }

    var commands: [ChildCommand] { made.withLock { $0.map(\.0) } }
    var children: [PlayedDevice] { made.withLock { $0.map(\.1) } }

    func spawn(_ command: ChildCommand) throws -> any RunningChild {
        let child = PlayedDevice(stderr: stderr)
        made.withLock { $0.append((command, child)) }
        return child
    }
}

/// A sandbox home with a project folder in it.
struct Sandbox {
    let home: URL
    let project: URL

    init() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("apogee-device-\(UUID().uuidString)")
        home = root.appendingPathComponent("home")
        project = home.appendingPathComponent("project")
        try FileManager.default.createDirectory(at: project, withIntermediateDirectories: true)
        try FileManager.default.createDirectory(at: home.appendingPathComponent(".apogee"), withIntermediateDirectories: true)
    }

    var apogeeHomes: [URL] { [home.appendingPathComponent(".apogee"), home.appendingPathComponent(".apogee-dev")] }
}
