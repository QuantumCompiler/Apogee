import BusinessJobs
import BusinessReads
import Foundation
import InfrastructureProcess
import Testing

@testable import PresentationGraph

/// The Code graph against a server (GUI 7c): an export and a report are
/// printed by the server and saved on this device where the person picked --
/// the server's own `-o` would write there -- and a new graph's folder is a
/// path on the server.
@Suite("Graph on a server", .timeLimit(.minutes(1)))
@MainActor
struct GraphOnServerTests {
    static let server = URL(string: "apogee-server://lab")!

    func connected(_ runner: ScriptedRunner, jobs: ScriptedJobs = ScriptedJobs([])) async -> GraphViewModel {
        runner.saying(["__complete", "graph", "stats"], "demo\n")
        runner.reading(["graph", "stats"], fixture("stats"))
        let model = GraphViewModel(runner: runner, starter: jobs)
        await model.connect(binary: Self.server)
        return model
    }

    @Test("an export asks -o - and saves what the server printed into the picked file here")
    func exportSavedHere() async {
        let runner = ScriptedRunner()
        runner.saying(["graph", "export", "mermaid"], "flowchart LR\n  a --> b\n")
        let model = await connected(runner)
        var written: [String: String] = [:]
        var said: [String] = []
        model.write = { text, file in written[file.path] = text }
        model.say = { said.append($0) }
        await model.export(.mermaid, to: URL(fileURLWithPath: "/Users/me/Documents/demo.mmd"))
        #expect(runner.calls.contains("run graph export mermaid --graph demo -o -"))
        #expect(written["/Users/me/Documents/demo.mmd"] == "flowchart LR\n  a --> b\n")
        #expect(said == ["Exported graph \"demo\" from the server to /Users/me/Documents/demo.mmd"])
        #expect(model.problem == nil)
    }

    @Test("the report is printed (no --out) and saved here")
    func reportSavedHere() async {
        let runner = ScriptedRunner()
        runner.saying(["graph", "report", "--graph"], "# demo\n")
        let model = await connected(runner)
        var written: [String: String] = [:]
        model.write = { text, file in written[file.path] = text }
        await model.saveReport(to: URL(fileURLWithPath: "/Users/me/demo-report.md"))
        #expect(runner.calls.contains("run graph report --graph demo"))
        #expect(written["/Users/me/demo-report.md"] == "# demo\n")
    }

    @Test("a file this device cannot write is said, nothing claimed saved")
    func writeFailureSaid() async {
        let runner = ScriptedRunner()
        runner.saying(["graph", "export", "html"], "<html></html>")
        let model = await connected(runner)
        var said: [String] = []
        model.say = { said.append($0) }
        model.write = { _, _ in throw CocoaError(.fileWriteNoPermission) }
        await model.export(.html, to: URL(fileURLWithPath: "/Users/me/demo.html"))
        #expect(model.problem?.hasPrefix("Could not save /Users/me/demo.html on this Mac") == true)
        #expect(said.isEmpty)
    }

    @Test("a new graph's folder is a path on the server, passed as typed")
    func buildFromServerPath() async {
        let runner = ScriptedRunner()
        let jobs = ScriptedJobs([ScriptedJob()])
        let model = await connected(runner, jobs: jobs)
        model.build(name: "site", source: "~/projects/site")
        #expect(jobs.starts.first?.arguments == ["graph", "build", "--source", "~/projects/site", "--graph", "site"])
    }
}
