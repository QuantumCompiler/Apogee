import BusinessJobs
import BusinessReads
import Foundation
import Testing

@testable import PresentationConsole

/// The console on a server (GUI 7c): a line runs there through the jobs core
/// as typed, and what the server cannot do is refused by the parity table's
/// remote column before anything starts.
@Suite("Console on a server", .timeLimit(.minutes(1)))
@MainActor
struct ConsoleOnServerTests {
    static let server = URL(string: "apogee-server://studio")!

    @Test("a line runs on the server as typed and completes there")
    func runsThere() async {
        let job = ScriptedJob()
        let starter = ScriptedJobs([job])
        let model = ConsoleViewModel(runner: ScriptedRunner(), starter: starter)
        model.connect(binary: Self.server)
        model.input = "models list"
        model.run()
        #expect(starter.starts == [["models", "list"]])
        job.say(.said("actor  mock"))
        job.end()
        #expect(await eventually { !model.isRunning })
        #expect(model.lines.map(\.text) == ["apogee models list", "actor  mock", "Done."])
    }

    @Test("the host-local commands and adding a key are refused on the server's terms, never started")
    func refusals() {
        let starter = ScriptedJobs([])
        let model = ConsoleViewModel(runner: ScriptedRunner(), starter: starter)
        model.connect(binary: Self.server)
        for line in ["reset", "auth add anthropic", "serve --port 8080"] {
            model.input = line
            model.run()
        }
        #expect(starter.starts.isEmpty)
        let problems = model.lines.filter { $0.kind == .problem }.map(\.text)
        #expect(problems.count == 3)
        #expect(problems.allSatisfy { $0.hasPrefix("Not run on the server: ") })
        #expect(problems[0].contains("the server's own prompt"))
        #expect(problems[1].contains("a key is added at the server itself"))
    }
}
