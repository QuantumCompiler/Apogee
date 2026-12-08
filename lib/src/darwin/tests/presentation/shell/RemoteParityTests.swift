import Foundation
import Testing

@testable import PresentationShell

/// The parity table's remote column (GUI 7c, ADR 0003's addendum): every
/// command's meaning on a server, held to the server's own command list --
/// the command door's classification (`GET /v1/harness/commands`), recorded
/// in `Fixtures/server-commands.json` by `scripts/capture-server-fixture.sh`.
private let here = URL(fileURLWithPath: #filePath).deletingLastPathComponent()

private func serverRows() throws -> [ServerCommandRow] {
    let data = try Data(contentsOf: here.appendingPathComponent("Fixtures/server-commands.json"))
    struct Document: Decodable { let data: [ServerCommandRow] }
    return try JSONDecoder().decode(Document.self, from: data).data
}

@Suite("Parity on a server")
struct RemoteParityTests {
    @Test("every row has a remote meaning, and every one not offered on a server says why")
    func everyRowClassified() {
        for place in ParityTable.places {
            if case .notRemote(let reason) = place.remote {
                #expect(!reason.isEmpty, "\(place.command) is not offered on a server with no reason")
            }
            if case .onServerAndHere(let here) = place.remote {
                #expect(!here.isEmpty, "\(place.command) names no part done on this device")
            }
        }
    }

    @Test("the column agrees with the server's own command list")
    func agreesWithTheServer() throws {
        let rows = try serverRows()
        #expect(rows.count >= 100, "the real list, not a stub")
        #expect(ParityTable.remoteViolations(server: rows) == [])
    }

    @Test("the law has teeth: a command the server refuses whole said to run there fails, as does a word with no row")
    func lawHasTeeth() throws {
        let rows = try serverRows()
        let planted = rows + [ServerCommandRow(words: "frobnicate run", door: "command")]
        #expect(ParityTable.remoteViolations(server: planted) == ["the server runs 'frobnicate', which has no place in the app -- classify it (ADR 0003)"])
        let refusedVoice = rows.map { $0.words.hasPrefix("voice") ? ServerCommandRow(words: $0.words, door: "refused") : $0 }
        #expect(ParityTable.remoteViolations(server: refusedVoice) == ["'voice' is said to run on a server, but the server refuses every verb of it"])
        let runsReset = rows.map { $0.words == "reset" ? ServerCommandRow(words: "reset", door: "command") : $0 }
        #expect(ParityTable.remoteViolations(server: runsReset) == [])
        #expect(ParityTable.remoteViolations(server: []) == ["no server commands -- the law would pass vacuously"])
    }

    @Test("the item's classification: keys and the host-local verbs are not offered, graph, video and voice are partly here, version is both")
    func classification() {
        func meaning(_ command: String) -> RemoteMeaning? { ParityTable.place(of: command)?.remote }
        for command in ["chat", "chats", "execute", "models", "config", "check", "providers", "system", "task", "bootstrap", "knowledge", "embed", "train", "datasets", "agents", "mcp", "symphonies", "review", "analyze", "auth", "__machine-schema", "__complete"] {
            #expect(meaning(command) == .onServer, "\(command)")
        }
        for command in ["graph", "video", "voice", "version"] {
            if case .onServerAndHere = meaning(command) {} else { Issue.record("\(command) is \(String(describing: meaning(command)))") }
        }
        for command in ["serve", "reset", "uninstall", "update", "acp", "tui", "__mcp-tools", "__device-tools", "__capabilities"] {
            if case .notRemote = meaning(command) {} else { Issue.record("\(command) is \(String(describing: meaning(command)))") }
        }
        if case .notRemote(let reason) = meaning("reset") { #expect(reason.contains("server")) }
    }

    @Test("on a server the console refuses by the remote column: the host-local commands and adding a key, the doors and editors as ever")
    func consoleRefusals() throws {
        let reset = try #require(ParityTable.refusal(of: ["reset"], onServer: true))
        #expect(reset.reason.contains("the server's own prompt"))
        #expect(ParityTable.refusal(of: ["reset"], onServer: false)?.reason.contains("the app") == true, "local refusals unchanged")
        #expect(ParityTable.refusal(of: ["auth", "add", "anthropic"], onServer: true)?.reason.contains("at the server itself") == true)
        #expect(ParityTable.refusal(of: ["auth", "add", "anthropic"], onServer: false) == nil, "a key is added locally as ever")
        #expect(ParityTable.refusal(of: ["auth", "list"], onServer: true) == nil)
        #expect(ParityTable.refusal(of: ["agents", "edit", "x"], onServer: true)?.words == ["agents", "edit"])
        #expect(ParityTable.refusal(of: ["chat"], onServer: true)?.words == ["chat"])
        #expect(ParityTable.refusal(of: ["models", "list"], onServer: true) == nil)
        #expect(ParityTable.refusal(of: ["serve", "status"], onServer: true) != nil)
    }

    @Test("every verb-level remote refusal is one the server refuses too")
    func verbRefusalsAgree() throws {
        let rows = try serverRows()
        for refusal in ParityTable.remoteVerbRefusals {
            let said = refusal.words.joined(separator: " ")
            #expect(rows.contains { $0.words == said && $0.door == "refused" }, "the server does not refuse '\(said)'")
        }
    }
}
