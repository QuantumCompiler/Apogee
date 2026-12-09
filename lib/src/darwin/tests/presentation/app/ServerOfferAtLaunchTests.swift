import BusinessJobs
import BusinessReads
import BusinessServer
import BusinessSession
import DataDiscovery
import DataPreferences
import DataProtocol
import Foundation
import InfrastructureProcess
import PresentationServer
import Synchronization
import Testing

@testable import PresentationApp

/// Every run the app makes, the harness's and the server window's, in one
/// order -- each runner answering from its own script.
private final class RunLog: @unchecked Sendable {
    private let runs = Mutex<[(who: String, arguments: [String], binary: URL)]>([])
    var all: [(who: String, arguments: [String], binary: URL)] { runs.withLock { $0 } }
    func add(_ who: String, _ arguments: [String], _ binary: URL) { runs.withLock { $0.append((who, arguments, binary)) } }
}

/// A runner that logs each run under `who` and answers from `reads`, a
/// refusal where `refusing` says, and nothing otherwise.
private final class LoggedRunner: CommandRunning, @unchecked Sendable {
    let who: String
    let log: RunLog
    let reads: [[String]: String]
    let refusing: [[String]: String]
    /// Runs that take a while, logged once they end rather than as they
    /// begin.
    let slow: Set<[String]>

    init(
        _ who: String, _ log: RunLog, reads: [[String]: String] = [:], refusing: [[String]: String] = [:],
        slow: Set<[String]> = []
    ) {
        self.who = who
        self.log = log
        self.reads = reads
        self.refusing = refusing
        self.slow = slow
    }

    func read(binary: URL, _ arguments: [String]) async -> ReadOutcome {
        log.add(who, arguments, binary)
        if let stderr = refusing[arguments] {
            var tail = BoundedTail()
            tail.append(Data(stderr.utf8))
            return .failed(exit: ChildExit(reason: .exited, status: 109), stderrTail: tail)
        }
        guard let text = reads[arguments] else { return .couldNotStart("no scripted read for \(arguments)") }
        return .document(ReadDocument(text: text)!)
    }

    func command(binary: URL, _ arguments: [String]) async -> CommandOutcome {
        if slow.contains(arguments) { try? await Task.sleep(for: .milliseconds(200)) }
        log.add(who, arguments, binary)
        return .done(stdout: "")
    }
}

/// Finds the binary at its recorded path and never opens a chat.
private final class FoundStarter: ChatStarting, @unchecked Sendable {
    func locateBinary() async -> DiscoveryOutcome {
        .found(
            FoundBinary(
                url: URL(fileURLWithPath: "/Users/someone/.local/bin/apogee"), source: .release, version: "0.2.4",
                versionLine: "apogee 0.2.4 (0bec6e7c, 2026-12-08, macos-arm64)"),
            skipped: [])
    }

    func openChat(binary: URL, launch: ChatLaunch) -> any ChatSession { fatalError("no session opens on Models") }
}

private func fixture(_ name: String) -> String {
    let tests = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    return (try? String(contentsOf: tests.appendingPathComponent("business/server/Fixtures/\(name)"), encoding: .utf8)) ?? ""
}

/// GUI 10b's anti-goal: on a Mac that does not serve, or against an older
/// binary, the harness is exactly today's -- its launch reads, then one offer
/// read after them, silent -- and the way in is not there.
@Suite("App: the Apogee Server window's offer (GUI 10b)", .timeLimit(.minutes(1)))
@MainActor
struct ServerOfferAtLaunchTests {
    private func launched(
        slow: Set<[String]> = [], _ server: (RunLog) -> LoggedRunner
    ) async -> (AppViewModel, RunLog) {
        let log = RunLog()
        let app = AppViewModel(
            info: nil, preferences: Preferences(store: MemoryStore(["route": "models"])), starter: FoundStarter(),
            runner: LoggedRunner("harness", log, slow: slow), children: ChildRegistry(), serverRunner: server(log))
        await app.start()
        return (app, log)
    }

    static let none = [
        ServerVerbs.status: fixture("serve-status-none.json"), ServerVerbs.service: fixture("serve-service-absent.json"),
        ServerVerbs.settings: fixture("config-get-serve-defaults.json"),
    ]

    @Test("a Mac that does not serve: the harness's launch reads are today's, the offer's after them, and no way in")
    func doesNotServe() async {
        let (app, log) = await launched { LoggedRunner("server", $0, reads: Self.none) }
        let (_, older) = await launched {
            LoggedRunner("server", $0, refusing: [ServerVerbs.status: "The following arguments were not expected: status\n"])
        }
        let harness = log.all.filter { $0.who == "harness" }.map(\.arguments)
        #expect(harness == older.all.filter { $0.who == "harness" }.map(\.arguments), "the harness reads what it read before")
        #expect(!harness.contains { $0.first == "serve" || $0 == ServerVerbs.settings })
        let lastHarness = log.all.lastIndex { $0.who == "harness" } ?? -1
        let firstServer = log.all.firstIndex { $0.who == "server" } ?? .max
        #expect(firstServer > lastHarness, "the offer is read after the harness's own launch reads")
        #expect(log.all.filter { $0.who == "server" }.map(\.arguments).first == ServerVerbs.status)
        #expect(!app.server.offered)
        #expect(ServerKeyMap.wayIn(offered: app.server.offered).isEmpty, "no item, no key")
        #expect(app.server.said.isEmpty)
    }

    /// Every place's launch reads are done when the launch is: none is left
    /// running behind it to land among the next place's, or after the offer
    /// (CI fix, 2026-12-08).
    @Test("a launch read that takes a while still lands before the offer is read")
    func slowLaunchReadBeforeTheOffer() async {
        let video = ["config", "get", "models.default_video"]
        let (_, log) = await launched(slow: [video]) { LoggedRunner("server", $0, reads: Self.none) }
        let read = log.all.firstIndex { $0.who == "harness" && $0.arguments == video }
        let firstServer = log.all.firstIndex { $0.who == "server" }
        #expect(read != nil, "the video's default read as part of the launch")
        #expect(firstServer != nil && read != nil && firstServer! > read!, "the offer after it")
    }

    @Test("an older binary: one status read, refused, and nothing said anywhere")
    func older() async {
        let (app, log) = await launched {
            LoggedRunner("server", $0, refusing: [ServerVerbs.status: "The following arguments were not expected: status\n"])
        }
        #expect(log.all.filter { $0.who == "server" }.map(\.arguments) == [ServerVerbs.status])
        #expect(!app.server.offered)
        #expect(app.server.said.isEmpty)
        #expect(app.shell.toast == nil)
    }

    @Test("a Mac that serves: the way in, and the reads over this Mac's binary")
    func serves() async {
        let (app, log) = await launched {
            LoggedRunner("server", $0, reads: [ServerVerbs.status: fixture("serve-status-running.json")])
        }
        #expect(app.server.offered)
        #expect(ServerKeyMap.wayIn(offered: app.server.offered).map(\.symbols) == ["⌥⌘S"])
        #expect(log.all.filter { $0.who == "server" }.allSatisfy { $0.binary.path == "/Users/someone/.local/bin/apogee" })
        #expect(app.server.subtitle == "apogee 0.2.4 (0bec6e7c, 2026-12-08, macos-arm64)")
    }

    @Test("becoming active reads the offer again, only once the launch is done")
    func becameActive() async {
        let log = RunLog()
        let app = AppViewModel(
            info: nil, preferences: Preferences(store: MemoryStore(["route": "models"])), starter: FoundStarter(),
            runner: LoggedRunner("harness", log), children: ChildRegistry(), serverRunner: LoggedRunner("server", log, reads: Self.none))
        await app.becameActive()
        #expect(log.all.isEmpty, "before the launch, nothing")
        await app.start()
        let reads = log.all.filter { $0.who == "server" && $0.arguments == ServerVerbs.status }.count
        await app.becameActive()
        #expect(log.all.filter { $0.who == "server" && $0.arguments == ServerVerbs.status }.count == reads + 1)
    }

    @Test("its place is remembered apart from the harness window's")
    func route() {
        let store = MemoryStore(["route": "models", "serverRoute": "people"])
        let app = AppViewModel(
            info: nil, preferences: Preferences(store: store), starter: FoundStarter(), runner: LoggedRunner("harness", RunLog()),
            children: ChildRegistry(), serverRunner: LoggedRunner("server", RunLog()))
        #expect(app.server.route == .people, "its own place, People (GUI 10c), remembered")
        #expect(app.shell.route == .models)
    }
}
