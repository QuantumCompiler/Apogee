import DataProtocol
import Foundation
import Testing

/// Recorded from the branch's binary (GUI 7d) in a throwaway home holding one
/// `mock` backend: `apogee __capabilities` and `apogee __machine-schema`.
private func recorded(_ name: String) -> String {
    let url = URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("Fixtures/\(name).json")
    return (try? String(contentsOf: url, encoding: .utf8)) ?? ""
}

@Suite("CapabilityDocument (the CLI's 59g, GUI 7d)")
struct CapabilityDocumentTests {
    @Test("the recorded local document: the caller, the mock backend, every list read")
    func local() throws {
        let document = try #require(CapabilityDocument(text: recorded("capabilities-local")))
        #expect(document.caller.kind == "local" && document.caller.name == nil)
        #expect(document.schema == "2026-12-05" && document.protocolVersion == 1)
        #expect(document.backends.map(\.name) == ["root"])
        #expect(document.defaultBackend?.type == "mock" && document.defaultBackend?.generates == true)
        #expect(document.collections.isEmpty && document.graphs.isEmpty && document.problems.isEmpty)
        #expect(!document.tools.isEmpty && document.tools.allSatisfy { !$0.name.isEmpty && $0.inputSchema.objectValue != nil })
        #expect(document.agents.contains { $0.name == "code-review" && $0.outputSchema })
        #expect(document.commands.contains { $0.family == "models" && $0.leaves.contains("models list") })
    }

    @Test("held to the binary's $defs/capability_document: every field it names is one this type reads")
    func heldToTheSchema() throws {
        let schema = try #require(JSONValue.parse(recorded("machine-schema-2026-12-10")))
        let definition = try #require(schema["$defs"]?["capability_document"])
        let top = try #require(definition["properties"]?.objectValue)
        #expect(Set(top.keys).isSubset(of: CapabilityDocument.readKeys[""] ?? []))
        for (key, property) in top {
            let entry = property["items"] ?? property
            guard let fields = entry["properties"]?.objectValue else { continue }
            #expect(Set(fields.keys).isSubset(of: CapabilityDocument.readKeys[key] ?? []), "\(key)")
        }
    }

    @Test("tolerant: a list missing is empty, an entry missing its name left out, a field added kept")
    func tolerant() throws {
        let document = try #require(
            CapabilityDocument(
                text: #"{"caller":{"kind":"app","name":"portfolio","since":"later"},"backends":[{"type":"mock"},{"name":"b","kind":"api","hologram":1}],"future":[1]}"#))
        #expect(document.caller.kind == "app" && document.caller.name == "portfolio")
        #expect(document.backends.map(\.name) == ["b"])
        #expect(document.backends.first?.kind == "api" && document.defaultBackend == nil)
        #expect(document.tools.isEmpty && document.commands.isEmpty)
        #expect(document.value["future"] == .array([.number(1)]))
        #expect(CapabilityDocument(text: "[1]") == nil && CapabilityDocument(text: "not json") == nil)
    }
}

@Suite("Structured output on the wire (the CLI's 59h, GUI 7d)")
struct StructuredOutputLineTests {
    @Test("a user line carries its schema; one without stays the line it was")
    func userLine() throws {
        let schema = try #require(JSONValue.parse(#"{"type":"object","required":["title"]}"#))
        #expect(DriverLine.user("Extract it.", schema: schema).encoded
            == #"{"type":"user","text":"Extract it.","schema":{"required":["title"],"type":"object"}}"#)
        #expect(DriverLine.user("hi").encoded == #"{"type":"user","text":"hi"}"#)
    }

    @Test("a result keeps the verdict; an ordinary result has none")
    func verdict() throws {
        let held = EventDecoder.decode(
            line: #"{"type":"result","turn":1,"text":"{\"title\": \"Engineer\"}","model":"claude","finish_reason":"stop","json":{"title":"Engineer"},"conforms":true,"attempts":1,"errors":[]}"#)
        guard case .result(let result) = held.kind else {
            Issue.record("no result")
            return
        }
        #expect(result.verdict == SchemaVerdict(json: .object(["title": .string("Engineer")]), conforms: true, attempts: 1, errors: []))
        let refused = EventDecoder.decode(
            line: #"{"type":"result","text":"mock response","conforms":false,"attempts":2,"errors":["/: the answer is not a JSON object"]}"#)
        guard case .result(let failed) = refused.kind else {
            Issue.record("no result")
            return
        }
        #expect(failed.verdict?.json == nil && failed.verdict?.attempts == 2 && failed.verdict?.errors.count == 1)
        guard case .result(let plain) = EventDecoder.decode(line: #"{"type":"result","text":"hi"}"#).kind else {
            Issue.record("no result")
            return
        }
        #expect(plain.verdict == nil)
    }

    @Test("a result says what its turn's tools did; an older result says nothing, and an unknown field is ignored (APG-34)")
    func turnTools() {
        guard
            case .result(let wrote) = EventDecoder.decode(
                line: #"{"type":"result","text":"Wrote it.","finish_reason":"stop","turn":1,"tools":{"ran":2,"failed":1,"files_changed":["/w/App.swift"],"commands":["swift build"],"later":true}}"#
            ).kind
        else {
            Issue.record("no result")
            return
        }
        #expect(wrote.tools == TurnTools(ran: 2, failed: 1, filesChanged: ["/w/App.swift"], commands: ["swift build"]))
        guard
            case .result(let claimed) = EventDecoder.decode(
                line: #"{"type":"result","text":"I've updated the files.","tools":{"ran":0,"failed":0,"files_changed":[],"commands":[]}}"#
            ).kind
        else {
            Issue.record("no result")
            return
        }
        #expect(claimed.tools?.noneRan == true)
        guard case .result(let older) = EventDecoder.decode(line: #"{"type":"result","text":"hi"}"#).kind else {
            Issue.record("no result")
            return
        }
        #expect(older.tools == nil, "an older binary says nothing: absent, never zero")
        guard case .result(let odd) = EventDecoder.decode(line: #"{"type":"result","text":"hi","tools":7}"#).kind else {
            Issue.record("no result")
            return
        }
        #expect(odd.tools == nil)
    }

    @Test("the session's capabilities say structured_output and client_tools; an older one says neither")
    func capabilities() {
        let session = EventDecoder.decode(
            line: #"{"type":"session","protocol_version":1,"model":"m","next_turn":1,"capabilities":{"events":[],"accepts":["user","tools"],"tools":true,"ask":true,"schema":"2026-12-05","structured_output":true,"client_tools":true}}"#)
        guard case .session(let info) = session.kind else {
            Issue.record("no session")
            return
        }
        #expect(info.capabilities?.structuredOutput == true && info.capabilities?.clientTools == true)
        let older = EventDecoder.decode(
            line: #"{"type":"session","protocol_version":1,"model":"m","next_turn":1,"capabilities":{"events":[],"accepts":[],"tools":true,"ask":true,"schema":"2026-10-13"}}"#)
        guard case .session(let old) = older.kind else {
            Issue.record("no session")
            return
        }
        #expect(old.capabilities?.structuredOutput == false && old.capabilities?.clientTools == false)
    }

    @Test("the client tools line names no grant; an empty one withdraws them")
    func clientToolsLine() {
        #expect(DriverLine.clientTools([.object(["name": .string("search"), "runs": .string("client")])]).encoded
            == #"{"type":"tools","tools":[{"name":"search","runs":"client"}]}"#)
        #expect(DriverLine.clientTools([]).encoded == #"{"type":"tools","tools":[]}"#)
    }
}

@Suite("ApogeeKit.schema (GUI 7d)")
struct KitSchemaTests {
    @Test("the package speaks the recorded binary's date; each feature names the date it needs")
    func dates() throws {
        let branch = try #require(MachineSchema(text: recorded("machine-schema-2026-12-10")))
        #expect(ApogeeKit.schema == branch.schema)
        #expect(KitFeature.allCases.allSatisfy { branch.offers($0) && $0.since <= ApogeeKit.schema })
        let older = try #require(MachineSchema(text: recorded("machine-schema")))
        #expect(!older.offers(.capabilities) && !older.offers(.clientTools))
    }

    @Test("an older binary is refused naming the date it needs, and what it announced")
    func unavailable() throws {
        let older = try #require(MachineSchema(text: recorded("machine-schema")))
        #expect(throws: KitUnavailable(feature: .structuredOutput, binarySchema: "2026-10-25")) {
            try MachineSchema.require(.structuredOutput, of: older)
        }
        #expect(throws: KitUnavailable(feature: .clientTools, binarySchema: nil)) {
            try MachineSchema.require(.clientTools, of: nil)
        }
        let said = KitUnavailable(feature: .clientTools, binarySchema: "2026-11-30").description
        #expect(said.contains("2026-12-05") && said.contains("2026-11-30"))
    }
}
