import BusinessReads
import DataProtocol
import Foundation
import InfrastructureProcess
import Synchronization
import Testing

/// `complete --json-schema … --output-format json`, recorded from the
/// branch's binary on a `mock` backend (it never answers JSON, so it never
/// conforms), and the conforming document hand-made to machine-mode.md's
/// example.
private func printed(_ name: String) -> String {
    let url = URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("Fixtures/\(name).json")
    return (try? String(contentsOf: url, encoding: .utf8)) ?? ""
}

/// What `__machine-schema` says, cut to its date.
private func schema(_ date: String) -> String {
    #"{"$id":"https://github.com/QuantumCompiler/Apogee/machine-schema/\#(date)","$defs":{},"x-apogee":{"protocol_version":1,"schema":"\#(date)"}}"#
}

/// A binary that answers `__machine-schema` with `date`, `__capabilities`
/// with `capabilities`, and `complete` with `completion` -- every call kept.
private final class KitBinary: CommandRunning, @unchecked Sendable {
    let date: String?
    let capabilities: String
    let completion: ReadOutcome
    private let log = Mutex<[[String]]>([])

    init(date: String?, capabilities: String = "{}", completion: ReadOutcome = .couldNotStart("unused")) {
        self.date = date
        self.capabilities = capabilities
        self.completion = completion
    }

    var calls: [[String]] { log.withLock { $0 } }

    func read(binary: URL, _ arguments: [String]) async -> ReadOutcome {
        log.withLock { $0.append(arguments) }
        return completion
    }

    func command(binary: URL, _ arguments: [String]) async -> CommandOutcome {
        log.withLock { $0.append(arguments) }
        switch arguments.first {
        case "__machine-schema":
            guard let date else { return .failed(exit: ChildExit(reason: .exited, status: 1), stderrTail: BoundedTail()) }
            return .done(stdout: schema(date))
        case "__capabilities": return .done(stdout: capabilities)
        default: return .failed(exit: ChildExit(reason: .exited, status: 1), stderrTail: BoundedTail())
        }
    }
}

private struct Posting: Decodable, Equatable {
    let title: String
    let company: String?
}

private let binary = URL(fileURLWithPath: "/opt/apogee/bin/apogee")
private let postingSchema = JSONValue.object([
    "type": .string("object"), "properties": .object(["title": .object(["type": .string("string")])]),
    "required": .array([.string("title")]),
])

@Suite("The typed calls as reads (the CLI's 59g and 59h, GUI 7d)")
struct KitCallsTests {
    @Test("capabilities: the schema asked first, then __capabilities as a command, its document typed")
    func capabilities() async throws {
        let fake = KitBinary(date: "2026-12-05", capabilities: #"{"caller":{"kind":"local"},"backends":[{"name":"root","type":"mock","default":true}]}"#)
        let document = try await fake.capabilities(binary: binary)
        #expect(document.defaultBackend?.name == "root")
        #expect(fake.calls == [["__machine-schema"], ["__capabilities"]])
    }

    @Test("an older binary is refused before the call runs, naming the date it needs")
    func olderBinary() async {
        let fake = KitBinary(date: "2026-10-25")
        await #expect(throws: KitUnavailable(feature: .capabilities, binarySchema: "2026-10-25")) {
            try await fake.capabilities(binary: binary)
        }
        await #expect(throws: KitUnavailable(feature: .structuredOutput, binarySchema: "2026-10-25")) {
            try await fake.complete("Extract.", schema: postingSchema, as: Posting.self, binary: binary)
        }
        let silent = KitBinary(date: nil)
        await #expect(throws: KitUnavailable(feature: .capabilities, binarySchema: nil)) {
            try await silent.capabilities(binary: binary)
        }
        #expect(fake.calls == [["__machine-schema"], ["__machine-schema"]], "nothing ran past the ask")
    }

    @Test("a conforming answer decodes into the caller's type; the prompt rides after --")
    func conforming() async throws {
        let document = try #require(ReadDocument(text: printed("complete-json-schema-conforming-handmade")))
        let fake = KitBinary(date: "2026-11-30", completion: .document(document))
        let posting = try await fake.complete(
            "-Extract: Engineer at Acme", instructions: "Answer as JSON.", backend: "claude", schema: postingSchema,
            as: Posting.self, binary: binary)
        #expect(posting == Posting(title: "Engineer", company: "Acme"))
        #expect(fake.calls.last == [
            "complete", "-m", "claude", "-s", "Answer as JSON.", "--json-schema", postingSchema.serialized, "--",
            "-Extract: Engineer at Acme",
        ])
    }

    @Test("the recorded non-conforming answer throws its errors and the raw text -- never a guess")
    func nonConforming() async throws {
        let document = try #require(ReadDocument(text: printed("complete-json-schema-nonconforming")))
        let fake = KitBinary(date: "2026-12-05", completion: .document(document))
        await #expect(throws: KitCallError.nonConforming(errors: ["/: the answer is not a JSON object"], text: "mock response")) {
            try await fake.complete("Extract.", backend: "root", schema: postingSchema, as: Posting.self, binary: binary)
        }
    }

    @Test("an answer that conforms but is not the caller's type, or a refusal, says so")
    func mismatches() async throws {
        let document = try #require(ReadDocument(text: printed("complete-json-schema-conforming-handmade")))
        let fake = KitBinary(date: "2026-12-05", completion: .document(document))
        await #expect {
            _ = try await fake.complete("Extract.", schema: postingSchema, as: [Int].self, binary: binary)
        } throws: { error in
            if case KitCallError.notDecodable(let type, _, _) = error { type == "Array<Int>" } else { false }
        }
        var tail = BoundedTail()
        tail.append(Data("apogee complete: --json-schema: the schema is not valid JSON\n".utf8))
        let refused = KitBinary(date: "2026-12-05", completion: .failed(exit: ChildExit(reason: .exited, status: 1), stderrTail: tail))
        await #expect {
            _ = try await refused.complete("Extract.", schema: .string("nope"), as: Posting.self, binary: binary)
        } throws: { error in
            "\(error)".contains("the schema is not valid JSON")
        }
    }
}
