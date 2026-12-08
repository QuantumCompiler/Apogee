import BusinessJobs
import BusinessReads
import Foundation
import InfrastructureProcess
import Testing

@testable import PresentationKnowledge

/// Knowledge against a server (GUI 7c): the export is printed by the server
/// and saved on this device where the person picked, and an ingest's path
/// is one on the server.
@Suite("Knowledge on a server", .timeLimit(.minutes(1)))
@MainActor
struct KnowledgeOnServerTests {
    static let server = URL(string: "apogee-server://lab")!

    @Test("the export asks no -o and saves what the server printed here")
    func exportSavedHere() async {
        let runner = ScriptedRunner()
        runner.reading(["knowledge", "list"], fixture("knowledge-list"))
        runner.answering(["knowledge", "export"], .done(stdout: "# Decisions\n"))
        let model = RecordsViewModel(runner: runner, starter: ScriptedJobs([]))
        await model.connect(binary: Self.server)
        var written: [String: String] = [:]
        var said: [String] = []
        model.write = { text, file in written[file.path] = text }
        model.say = { said.append($0) }
        await model.export(to: URL(fileURLWithPath: "/Users/me/knowledge.md"), markdown: true, anonymize: false)
        #expect(runner.calls.contains("run knowledge|export|--format|markdown"))
        #expect(written["/Users/me/knowledge.md"] == "# Decisions\n")
        #expect(said == ["Exported the records from the server to /Users/me/knowledge.md"])
        #expect(model.failure == nil)
    }

    @Test("a refused export is said in the CLI's words; nothing is saved")
    func exportRefused() async {
        let runner = ScriptedRunner()
        runner.reading(["knowledge", "list"], fixture("knowledge-list"))
        runner.answering(["knowledge", "export"], .failed(exit: ChildExit(reason: .exited, status: 1), stderrTail: tail("apogee knowledge: no records")))
        let model = RecordsViewModel(runner: runner, starter: ScriptedJobs([]))
        await model.connect(binary: Self.server)
        var written = 0
        model.write = { _, _ in written += 1 }
        await model.export(to: URL(fileURLWithPath: "/Users/me/knowledge.json"), markdown: false, anonymize: false)
        #expect(written == 0)
        #expect(model.failure?.contains("no records") == true)
    }

    @Test("the ingest sheet types a path on the server; this Mac's chooses one")
    func ingestReach() async {
        let model = CollectionsViewModel(runner: ScriptedRunner(), starter: ScriptedJobs([]))
        await model.connect(binary: Self.server)
        #expect(model.reach.onServer)
        let here = CollectionsViewModel(runner: ScriptedRunner(), starter: ScriptedJobs([]))
        await here.connect(binary: URL(fileURLWithPath: "/usr/local/bin/apogee"))
        #expect(!here.reach.onServer)
    }
}
