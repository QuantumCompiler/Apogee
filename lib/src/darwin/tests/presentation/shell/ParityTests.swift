import Foundation
import Testing

@testable import PresentationShell

/// The parity law (ADR 0003): the table held to the binary's own command
/// words, recorded in `Fixtures/command-words.txt` by
/// `scripts/refresh-parity-fixture.sh`.
private let here = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
private let appRoot = here.deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
private let repoRoot = appRoot.deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()

private func fixtureVerbs() throws -> [String] {
    try String(contentsOf: here.appendingPathComponent("Fixtures/command-verbs.txt"), encoding: .utf8)
        .split(whereSeparator: \.isNewline).map(String.init)
}

private func fixtureWords() throws -> [String] {
    try String(contentsOf: here.appendingPathComponent("Fixtures/command-words.txt"), encoding: .utf8)
        .split(whereSeparator: \.isNewline).map(String.init)
}

@Suite("Parity")
struct ParityTests {
    @Test("every command word the binary answers has its place, and nothing classified has vanished")
    func everyWordPlaced() throws {
        let words = try fixtureWords()
        #expect(words.count >= 25, "the real word list, not a stub")
        #expect(ParityTable.violations(words: words) == [])
    }

    @Test("an unclassified word fails by name, a vanished command too; an empty list never passes")
    func lawHasTeeth() throws {
        let words = try fixtureWords()
        #expect(ParityTable.violations(words: words + ["frobnicate"]) == ["'frobnicate' has no place in the app -- classify it (ADR 0003)"])
        #expect(ParityTable.violations(words: words.filter { $0 != "voice" }) == ["'voice' is classified, but the binary no longer has it"])
        #expect(ParityTable.violations(words: []) == ["no command words -- the law would pass vacuously"])
    }

    @Test("today's truth: thirty-three screens -- serve status, reload and service the Apogee Server window's (GUI 10b), devices and apps its places since GUI 10d, serve activity and audit since GUI 10e, people and usage since GUI 10c -- no gap, the console's two, the carve-outs, acp among them (5a), the plumbing, __capabilities the fourth (59g), __device-tools the fifth (7b)")
    func census() {
        func count(_ match: (CommandPlace.Kind) -> Bool) -> Int { ParityTable.places.filter { match($0.kind) }.count }
        #expect(count { if case .screen = $0 { true } else { false } } == 33)
        #expect(count { if case .queued = $0 { true } else { false } } == 0)
        #expect(ParityTable.place(of: "serve activity")?.kind == .screen(module: "PresentationServer"))
        #expect(ParityTable.place(of: "audit")?.kind == .screen(module: "PresentationServer"))
        #expect(ParityTable.place(of: "people")?.kind == .screen(module: "PresentationServer"))
        #expect(ParityTable.place(of: "usage")?.kind == .screen(module: "PresentationServer"))
        #expect(ParityTable.place(of: "people")?.remote == .onServer && ParityTable.place(of: "usage")?.remote == .onServer)
        #expect(count { $0 == .console } == 2)
        #expect(count { if case .carvedOut = $0 { true } else { false } } == 5)
        #expect(count { $0 == .plumbing } == 5)
    }

    /// GUI 10d: devices and apps are the Apogee Server window's places; the
    /// console still runs their verbs as typed, and pair stays refused there.
    @Test("10d: devices and apps are Apogee Server places, their verbs still run at the console, pair still refused")
    func devicesAndAppsRows() throws {
        for command in ["devices", "apps"] {
            let place = try #require(ParityTable.place(of: command))
            #expect(place.kind == .screen(module: "PresentationServer"), "\(command)")
            #expect(place.remote == .onServer, "\(command)")
        }
        for path in [["devices", "list"], ["devices", "pending", "cancel"], ["devices", "admin"], ["apps", "scope"], ["apps", "revoke"]] {
            #expect(ParityTable.refusal(of: path) == nil, "\(path)")
        }
        #expect(ParityTable.refusal(of: ["devices", "pair"]) != nil)
        #expect(ParityTable.refusal(of: ["apps", "pair"]) != nil)
    }

    /// GUI 10e: serve activity and audit are the Apogee Server window's
    /// Activity and Audit; the console still runs them, and bare serve stays refused.
    @Test("10e: serve activity and audit are Apogee Server places, run at the console as typed, bare serve still refused")
    func activityAndAuditRows() throws {
        let audit = try #require(ParityTable.place(of: "audit"))
        #expect(audit.remote == .onServer)
        let activity = try #require(ParityTable.place(of: "serve activity"))
        guard case .notRemote = activity.remote else {
            Issue.record("serve activity is \(activity.remote) on a server")
            return
        }
        for path in [["serve", "activity"], ["audit", "list"], ["audit", "list", "--actor", "device"]] {
            #expect(ParityTable.refusal(of: path) == nil, "\(path)")
        }
        #expect(ParityTable.refusal(of: ["serve"]) != nil)
    }

    /// GUI 5a: the CLI's 56a carved `acp` out of the shell -- an agent host
    /// runs it over its own stdio -- and its exec line refuses it by prefix,
    /// `acp registration` (56d) with it. The app mirrors that row.
    @Test("5a: acp is a carve-out as the shell's row is -- an agent host such as Xcode starts it over its own stdio, the app never does, its registration in Settings › Xcode")
    func acpRow() throws {
        let acp = try #require(ParityTable.place(of: "acp"))
        guard case .carvedOut(let reason) = acp.kind else {
            Issue.record("acp is \(acp.kind), not a carve-out")
            return
        }
        #expect(reason.contains("agent host that starts it over its own stdio") && reason.contains("Xcode"))
        #expect(reason.contains("the app never starts it"))
        #expect(reason.contains("Settings › Xcode") && reason.contains("apogee acp registration"))
        #expect(acp.note.contains("Settings › Xcode"))
        #expect(ParityTable.refusal(of: ["acp"])?.reason == reason)
        #expect(ParityTable.refusal(of: ["acp", "registration"])?.words == ["acp"], "refused by acp's prefix, as the exec line refuses it")
        #expect(ParityTable.refusal(of: ["acpx"]) == nil)
    }

    @Test("5a: the mcp, config and check rows name Settings › Xcode, and mcp's says the pane never connects")
    func xcodeRows() throws {
        for command in ["mcp", "config", "check"] {
            let row = try #require(ParityTable.place(of: command))
            #expect(row.note.contains("Settings › Xcode"), "\(command)")
        }
        let mcp = try #require(ParityTable.place(of: "mcp"))
        #expect(mcp.note.contains("mcp create --from xcode") && mcp.note.contains("never mcp list or mcp test"))
        let config = try #require(ParityTable.place(of: "config"))
        #expect(config.note.contains("config get") && config.note.contains("config delete-mcp-server"))
    }

    @Test("4i: the rows name what Training, Models, Suites and the session now cover -- adapters, pull, the CLI's fit, a chat under a suite")
    func trainingAndSuitesRows() throws {
        let train = try #require(ParityTable.place(of: "train"))
        #expect(train.note.contains("--adapter") && train.note.contains("--suite") && train.note.contains("--judge"))
        let datasets = try #require(ParityTable.place(of: "datasets"))
        #expect(datasets.note.contains("pull"))
        let chat = try #require(ParityTable.place(of: "chat"))
        #expect(chat.note.contains("--suite") && chat.note.contains("/suite"))
        let config = try #require(ParityTable.place(of: "config"))
        #expect(config.note.contains("set-backend --adapters") && config.note.contains("PresentationModels"))
        let models = try #require(ParityTable.place(of: "models"))
        #expect(models.note.contains("models status --suite"))
    }

    @Test("4j: the train row names the pipelines and the cycle -- their verbs, and the schedule left the person's")
    func pipelinesAndCycleRow() throws {
        let train = try #require(ParityTable.place(of: "train"))
        #expect(train.kind == .screen(module: "PresentationTraining"))
        #expect(train.note.contains("Pipelines") && train.note.contains("Cycle"))
        #expect(train.note.contains("train pipeline run|resume|status"))
        #expect(train.note.contains("train cycle run|status|halt|resume"))
        #expect(train.note.contains("launchd or cron"), "nothing schedules the cycle from the app")
    }

    @Test("a verb an item placed is named on its family's row: train pipeline list and show, the named pipelines' plans (M14)")
    func pipelineSpecsPlaced() throws {
        let train = try #require(ParityTable.place(of: "train"))
        #expect(train.note.contains("train pipeline list|show"))
    }

    @Test("a verb an item placed is named on its family's row: chats show, a resumed chat's turns in the session window (M7)")
    func chatsShowPlaced() throws {
        let chats = try #require(ParityTable.place(of: "chats"))
        #expect(chats.kind == .screen(module: "PresentationSessions"))
        #expect(chats.note.contains("`chats show`"))
        #expect(chats.note.contains("session window (PresentationSession)"))
    }

    @Test("a screen names a module the app has: its folder exists")
    func screensAreReal() {
        for place in ParityTable.places {
            guard case .screen(let module) = place.kind else { continue }
            #expect(module.hasPrefix("Presentation"), "\(place.command): \(module) is no Presentation module")
            let package = module.dropFirst("Presentation".count).lowercased()
            let folder = appRoot.appendingPathComponent("source/presentation/\(package)").path
            #expect(FileManager.default.fileExists(atPath: folder), "\(place.command): no module at \(folder)")
        }
    }

    @Test("a gap names an item the backlog still holds: shipping it flips the row to its screen")
    func gapsAreQueued() throws {
        let index = try String(
            contentsOf: repoRoot.appendingPathComponent("lib/documentation/backlog/darwin/README.md"), encoding: .utf8)
        for place in ParityTable.places {
            guard case .queued(let item) = place.kind else { continue }
            #expect(index.contains("| \(item) |"), "\(place.command): \(item) is no row of the backlog -- flip it to its screen")
        }
    }

    @Test("the console refuses a carve-out by its row's reason, a door and an $EDITOR verb by theirs, and nothing else")
    func refusals() {
        #expect(ParityTable.refusal(of: ["reset", "-y"])?.reason.contains("data directory the running app stands on") == true)
        #expect(ParityTable.refusal(of: ["serve"])?.reason.contains("orphan") == true)
        #expect(ParityTable.refusal(of: ["uninstall"])?.reason.contains("never uninstalls the binary it runs") == true)
        #expect(ParityTable.refusal(of: ["chat", "-m", "local"])?.reason.contains("New session (⌘N)") == true)
        #expect(ParityTable.refusal(of: ["execute"])?.reason.contains("New execute session (⌥⌘N)") == true)
        #expect(ParityTable.refusal(of: ["tui"])?.reason.contains("full-screen shell's counterpart") == true)
        #expect(ParityTable.refusal(of: ["agents", "edit", "code-review"])?.words == ["agents", "edit"])
        #expect(ParityTable.refusal(of: ["symphonies", "edit", "digest"])?.reason.contains("$EDITOR") == true)
        for path in [["models"], ["chats", "list"], ["agents"], ["agents", "list"], ["symphonies", "play", "edit"], ["executes"], ["nothing"], []] {
            #expect(ParityTable.refusal(of: path) == nil, "\(path)")
        }
    }

    @Test("the refusals are the CLI exec line's set, word for word: the three doors, the two $EDITOR verbs, the four carve-outs -- each carve-out by its row's reason")
    func refusalSet() {
        // tui_parity.cpp's kRefusals as a set, in the app's own order: the
        // doors, the $EDITOR verbs, the live credentials (the CLI's 59a, 59f),
        // then the carve-outs in the table's rows.
        #expect(ParityTable.refusals.map { $0.words.joined(separator: " ") }
            == ["chat", "execute", "tui", "agents edit", "symphonies edit", "devices pair", "apps pair", "serve", "acp", "reset", "uninstall", "update"])
        for place in ParityTable.places {
            guard case .carvedOut(let reason) = place.kind else { continue }
            #expect(ParityTable.refusal(of: [place.command])?.reason == reason, "\(place.command)")
        }
        for refusal in ParityTable.refusals {
            #expect(refusal.words.count <= 2 && !refusal.reason.isEmpty)
            #expect(ParityTable.place(of: refusal.words[0]) != nil, "a refusal names a classified command")
        }
    }

    /// The set read from the CLI's own table, so a refusal the exec line
    /// gains or drops fails here the day it lands (5a: `acp`).
    @Test("the refusals are the exec line's kRefusals as a set, read from tui_parity.cpp itself")
    func refusalSetIsTheExecLines() throws {
        let table = try String(
            contentsOf: repoRoot.appendingPathComponent("lib/src/cli/source/presentation/cli/tui_parity.cpp"), encoding: .utf8)
        let start = try #require(table.range(of: "constexpr std::array kRefusals{"))
        let end = try #require(table.range(of: "};", range: start.upperBound..<table.endIndex))
        let block = String(table[start.upperBound..<end.lowerBound])
        let regex = try NSRegularExpression(pattern: #"ShellRefusal\{"([^"]+)""#)
        let words = regex.matches(in: block, range: NSRange(block.startIndex..., in: block)).compactMap {
            Range($0.range(at: 1), in: block).map { String(block[$0]) }
        }
        #expect(words.count >= 9, "the real table, not a stub")
        #expect(Set(words) == Set(ParityTable.refusals.map { $0.words.joined(separator: " ") }))
    }

    @Test("a refusal of a command the binary no longer has fails by name, as does one with no reason")
    func refusalLaw() throws {
        let words = try fixtureWords()
        let planted = ParityTable.refusals + [Refusal("frobnicate edit", "it would"), Refusal("agents purge", "")]
        #expect(ParityTable.violations(words: words, refusals: planted) == [
            "the console refuses 'frobnicate edit', which the binary no longer has",
            "the console refuses 'agents purge' with no reason",
        ])
        #expect(ParityTable.violations(words: words.filter { $0 != "symphonies" }).contains("the console refuses 'symphonies edit', which the binary no longer has"))
    }
}

/// GUI 10b: `serve` split by verb -- refused bare, exactly as the CLI's exec
/// line refuses it, its verbs the Apogee Server window's -- held to the
/// binary's own verbs, recorded in `Fixtures/command-verbs.txt`.
@Suite("Parity by verb (GUI 10b)")
struct ParityVerbTests {
    @Test("every verb of a family split by verb has its row, and none has vanished")
    func everyVerbPlaced() throws {
        let verbs = try fixtureVerbs()
        #expect(verbs.contains("serve status"), "the real verb list, not a stub")
        #expect(ParityTable.splitFamilies == ["serve"])
        #expect(ParityTable.violations(verbs: verbs) == [])
        for verb in ["serve status", "serve reload", "serve service"] {
            #expect(ParityTable.place(of: verb)?.kind == .screen(module: "PresentationServer"), "\(verb)")
        }
    }

    @Test("the verbs law has teeth: an unclassified verb and a vanished one fail by name, no verbs never passes")
    func verbLawHasTeeth() throws {
        let verbs = try fixtureVerbs()
        #expect(ParityTable.violations(verbs: verbs + ["serve frobnicate"]) == ["'serve frobnicate' has no place in the app -- classify it (ADR 0003)"])
        #expect(ParityTable.violations(verbs: verbs.filter { $0 != "serve reload" }) == ["'serve reload' is classified, but the binary no longer has it"])
        #expect(ParityTable.violations(verbs: []) == ["no verbs of 'serve' -- the law would pass vacuously"])
        #expect(ParityTable.violations(verbs: verbs + ["models frobnicate"]) == [], "a family not split is the console's whole")
    }

    @Test("bare serve is refused, with its flags too; its verbs run -- the exec line's exact refusal")
    func exactRefusal() {
        #expect(ParityTable.refusal(of: ["serve"])?.reason.contains("orphan") == true)
        #expect(ParityTable.refusal(of: ["serve", "--port", "0"])?.words == ["serve"])
        #expect(ParityTable.refusal(of: ["serve", "frobnicate"])?.words == ["serve"], "an unclassified word is refused")
        for path in [["serve", "status"], ["serve", "reload"], ["serve", "service", "stop"], ["serve", "activity"], ["serve", "status", "--output-format", "json"]] {
            #expect(ParityTable.refusal(of: path) == nil, "\(path)")
        }
        #expect(ParityTable.refusals.first { $0.words == ["serve"] }?.exact == true)
        #expect(ParityTable.refusals.filter(\.exact).map(\.words) == [["serve"]])
        // On a server, the whole family is refused: it is this Mac's own server.
        #expect(ParityTable.refusal(of: ["serve", "status"], onServer: true) != nil)
        #expect(ParityTable.refusal(of: ["serve", "service", "start"], onServer: true) != nil)
        #expect(ParityTable.remoteRefusals.allSatisfy { !$0.exact })
    }

    @Test("verb rows are not top-level words: the word law and the remote refusals hold the families alone")
    func verbRowsApart() throws {
        let words = try fixtureWords()
        #expect(!words.contains("serve status"))
        #expect(ParityTable.violations(words: words) == [])
        #expect(!ParityTable.remoteRefusals.contains { $0.words.count > 1 && $0.words[0] == "serve" })
    }
}

/// GUI 4k: each family's row names the verbs its screen now reaches -- the
/// seven gaps the CLI/GUI audit found (2026-10-22), each console-reachable
/// only until then.
@Suite("Parity rows reach the remaining verbs (GUI 4k)")
struct RemainingVerbsRowTests {
    @Test("chats: Sessions compacts a saved chat, shows its info and what recall holds, with Forget beside it")
    func chatsRow() throws {
        let chats = try #require(ParityTable.place(of: "chats"))
        #expect(chats.note.contains("chats compact") && chats.note.contains("chats info") && chats.note.contains("chats recall"))
    }

    @Test("providers: one scanned provider registers from its row")
    func providersRow() throws {
        let providers = try #require(ParityTable.place(of: "providers"))
        #expect(providers.note.contains("register") && providers.note.contains("config add-backend"))
    }

    @Test("config: a backend's server_tools consent is shown where the backend is")
    func configRow() throws {
        let config = try #require(ParityTable.place(of: "config"))
        #expect(config.note.contains("server_tools") && config.note.contains("delete-mcp-server"))
    }

    @Test("graph: exported, its report saved, deduped and deleted")
    func graphRow() throws {
        let graph = try #require(ParityTable.place(of: "graph"))
        #expect(graph.note.contains("graph export html|graphml|mermaid") && graph.note.contains("graph report --out"))
        #expect(graph.note.contains("graph dedupe") && graph.note.contains("graph delete"))
    }

    @Test("mcp: a server removed from the Library")
    func mcpRow() throws {
        let mcp = try #require(ParityTable.place(of: "mcp"))
        #expect(mcp.note.contains("removed"))
    }

    @Test("knowledge: a record's raw conversation, as knowledge info --raw prints it")
    func knowledgeRow() throws {
        let knowledge = try #require(ParityTable.place(of: "knowledge"))
        #expect(knowledge.note.contains("knowledge info --raw"))
    }

    @Test("__machine-schema: the app reads it at launch for what the binary can do -- still plumbing, never a page")
    func machineSchemaRow() throws {
        let schema = try #require(ParityTable.place(of: "__machine-schema"))
        #expect(schema.kind == .plumbing)
        #expect(schema.note.contains("at launch"))
    }
}
