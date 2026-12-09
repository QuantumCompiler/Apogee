import BusinessSession
import DataProtocol
import Foundation
import InfrastructureProcess
import Synchronization
import Testing

/// A child that keeps every line written to it.
private final class KeptChild: RunningChild, @unchecked Sendable {
    let lines: AsyncStream<String>
    private let continuation: AsyncStream<String>.Continuation
    let written = Mutex<[String]>([])

    init() { (lines, continuation) = AsyncStream.makeStream(of: String.self) }

    var stderrTail: BoundedTail { BoundedTail() }
    var processIdentifier: Int32? { nil }
    func write(_ data: Data) throws { written.withLock { $0.append(String(decoding: data, as: UTF8.self)) } }
    func closeInput() { continuation.finish() }
    func interrupt() {}
    func terminate() { continuation.finish() }
    func kill() { continuation.finish() }
    func waitForExit() async -> ChildExit { ChildExit(reason: .exited, status: 0) }
}

private struct KeptSpawner: ChildSpawner {
    let child: KeptChild
    func spawn(_ command: ChildCommand) throws -> any RunningChild { child }
}

@Suite("A device's lines through the session (GUI 7b)")
struct DeviceWriteTests {
    @Test("a device line is written to the session's child as one line; a closed session refuses it")
    func written() async throws {
        let child = KeptChild()
        let session = MachineSession.start(
            spawner: KeptSpawner(child: child), command: ChildCommand(executable: URL(fileURLWithPath: "/x")), hello: nil)
        let chat: any ChatSession = session
        try await chat.sendDevice(.toolResult(callID: "dt-1", content: "ok", isError: false))
        #expect(child.written.withLock { $0 } == [#"{"type":"tool_result","call_id":"dt-1","content":"ok","is_error":false}"# + "\n"])
        await session.close()
        await #expect(throws: SessionError.notRunning) { try await chat.sendDevice(.toolCancel(callID: "dt-1")) }
    }
}
