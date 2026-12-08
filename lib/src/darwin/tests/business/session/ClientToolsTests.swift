import BusinessSession
import DataProtocol
import Foundation
import InfrastructureProcess
import Synchronization
import Testing

/// An app's tool, as an embedder writes one.
private final class SearchPostings: ClientTool {
    let name: String
    var description: String { "Searches my job store." }
    var inputSchema: JSONValue { .object(["type": .string("object")]) }
    var kind: String? { "search" }
    let seen: Mutex<[JSONValue]>
    let cancelled: Mutex<Bool>

    init(name: String = "search_postings") {
        self.name = name
        seen = Mutex([])
        cancelled = Mutex(false)
    }

    func call(_ arguments: JSONValue) async throws -> JSONValue {
        seen.withLock { $0.append(arguments) }
        if arguments["q"]?.stringValue == "cancel" {
            // Works until its turn is cancelled.
            while !Task.isCancelled { try? await Task.sleep(for: .milliseconds(10)) }
            cancelled.withLock { $0 = true }
            return .string("too late")
        }
        if arguments["q"]?.stringValue == "fail" { throw Refused() }
        return .string("2 postings for \(arguments["q"]?.stringValue ?? "")")
    }

    struct Refused: Error, CustomStringConvertible {
        var description: String { "the store is locked" }
    }
}

private func answer(_ events: [SessionEvent]) -> String? {
    for case .event(let event) in events.reversed() {
        if case .result(let result) = event.kind { return result.text }
    }
    return nil
}

@Suite("An app's own tools on a session (the CLI's 60c, GUI 7d)")
struct ClientToolsTests {
    @Test("declared after hello, each request answered with its result, the definition marked runs: client")
    func exchange() async throws {
        let fake = try FakeApogee()
        let session = MachineSession.start(spawner: ProcessSpawner(), command: fake.command(.clientTools), hello: hello)
        let tool = SearchPostings()
        let host = try await ClientToolHost.serve([tool], on: session)
        var reader = EventReader(host.events)
        try await session.send(user: "rust")
        let first = await reader.untilKind { if case .result = $0 { true } else { false } }
        #expect(answer(first) == "tool said: 2 postings for rust")
        #expect(first.contains { if case .event(let e) = $0 { e.type == "tool_request" } else { false } }, "the request passes through")
        try await session.send(user: "fail")
        let second = await reader.untilKind { if case .result = $0 { true } else { false } }
        #expect(answer(second) == "tool said: the store is locked (error)")
        await session.close()
        _ = await reader.untilEnded()
        let lines = fake.received
        #expect(lines.first?.contains(#""type":"hello""#) == true)
        let declared = try #require(lines.dropFirst().first.flatMap(JSONValue.parse))
        #expect(declared["type"] == .string("tools") && declared["grant"] == nil)
        #expect(declared["tools"]?.arrayValue?.first == tool.definition)
        #expect(tool.definition["runs"] == .string("client") && tool.definition["permission"] == .string("client"))
        #expect(lines.contains(#"{"type":"tool_result","call_id":"dt-1","content":"2 postings for rust","is_error":false}"#))
        #expect(tool.seen.withLock { $0 } == [.object(["q": .string("rust")]), .object(["q": .string("fail")])])
    }

    @Test("a cancel while a call waits: tool_cancel stops the app's work, and no result is sent for it")
    func cancel() async throws {
        let fake = try FakeApogee()
        let session = MachineSession.start(spawner: ProcessSpawner(), command: fake.command(.clientTools), hello: hello)
        let tool = SearchPostings()
        let host = try await ClientToolHost.serve([tool], on: session)
        var reader = EventReader(host.events)
        try await session.send(user: "cancel")
        _ = await reader.until { if case .event(let e) = $0 { e.type == "tool_request" } else { true } }
        try await session.cancel()
        let ended = await reader.untilKind { if case .result = $0 { true } else { false } }
        #expect(ended.contains { if case .event(let e) = $0 { e.type == "tool_cancel" } else { false } })
        for _ in 0..<200 where !tool.cancelled.withLock({ $0 }) { try await Task.sleep(for: .milliseconds(10)) }
        #expect(tool.cancelled.withLock { $0 })
        await session.close()
        _ = await reader.untilEnded()
        #expect(!fake.received.contains { $0.contains("tool_result") })
    }

    @Test("a bad name is refused before anything is sent", arguments: [
        "ask_user", "find_tools", "mcp__x", "device__mac__read", "app__a", "has space", "", String(repeating: "a", count: 65),
    ])
    func badName(_ name: String) async throws {
        let fake = try FakeApogee()
        let session = MachineSession.start(spawner: ProcessSpawner(), command: fake.command(.clientTools), hello: hello)
        await #expect {
            _ = try await ClientToolHost.serve([SearchPostings(name: name)], on: session)
        } throws: { error in
            if case ClientToolRefusal.refused(let reasons) = error { reasons.count == 1 } else { false }
        }
        await session.close()
        var reader = EventReader(session)
        _ = await reader.untilEnded()
        #expect(fake.received.count == 1, "the hello alone")
    }

    @Test("the same name twice is refused")
    func twice() async throws {
        #expect(ClientToolNames.refusals([SearchPostings(), SearchPostings()]) == ["'search_postings' is offered twice"])
        #expect(ClientToolNames.refusals([SearchPostings(name: "search-postings_2")]).isEmpty)
    }

    @Test("a binary before 60c is refused naming the date it needs; nothing is sent")
    func olderBinary() async throws {
        let fake = try FakeApogee()
        let session = MachineSession.start(spawner: ProcessSpawner(), command: fake.command(.conversation), hello: hello)
        await #expect(throws: KitUnavailable(feature: .clientTools, binarySchema: "2026-10-13")) {
            _ = try await ClientToolHost.serve([SearchPostings()], on: session)
        }
        await session.close()
        var reader = EventReader(session)
        _ = await reader.untilEnded()
        #expect(fake.received.count == 1)
    }
}

@Suite("A turn held to a schema (the CLI's 59h, GUI 7d)")
struct StructuredTurnTests {
    private let schema = JSONValue.object(["type": .string("object"), "required": .array([.string("title")])])

    @Test("the user line carries the schema; the result keeps the verdict")
    func held() async throws {
        let fake = try FakeApogee()
        let session = MachineSession.start(spawner: ProcessSpawner(), command: fake.command(.structured), hello: hello)
        var reader = EventReader(session)
        _ = await reader.untilKind { if case .session = $0 { true } else { false } }
        try await session.send(user: "Extract.", schema: schema)
        let events = await reader.untilKind { if case .result = $0 { true } else { false } }
        guard case .event(let last) = events.last, case .result(let result) = last.kind else {
            Issue.record("no result")
            return
        }
        #expect(result.verdict?.conforms == true && result.verdict?.json?["title"] == .string("Engineer"))
        await session.close()
        _ = await reader.untilEnded()
        #expect(fake.received.contains(#"{"type":"user","text":"Extract.","schema":{"required":["title"],"type":"object"}}"#))
    }

    @Test("a session that says no structured output refuses the line, naming the date; nothing is sent")
    func olderBinary() async throws {
        let fake = try FakeApogee()
        let session = MachineSession.start(spawner: ProcessSpawner(), command: fake.command(.conversation), hello: hello)
        _ = await session.sessionInfo()
        await #expect(throws: KitUnavailable(feature: .structuredOutput, binarySchema: "2026-10-13")) {
            try await session.send(user: "Extract.", schema: schema)
        }
        await session.close()
        var reader = EventReader(session)
        _ = await reader.untilEnded()
        #expect(fake.received.count == 1)
    }
}
