import BusinessJobs
import BusinessReads
import DataProtocol
import Foundation
import InfrastructureProcess
import JobMatchEngine
import Testing

/// The worked example's test (the CLI's 60d). Hermetic every time: a scripted
/// runner and job starter stand in for the binary, so what the engine asks
/// for and how it reads the answers is pinned with no process. Against a real
/// binary on the mock backend in a throwaway home only where one is at hand
/// (`APOGEE_EXAMPLE_BINARY`, else an install in ~/.local/bin), and skipped,
/// said, otherwise -- the way the Mac app's real-binary pass is.
@Suite("JobMatchEngine, scripted")
struct JobMatchEngineTests {
    let binary = URL(fileURLWithPath: "/opt/apogee")

    @Test("each task asks for a schema and decodes the typed answer")
    func typedAnswers() async throws {
        let runner = ScriptedRunner(answers: [
            "postings": #"{"title":"Senior Swift Engineer","company":"Lumen Labs","skills":["Swift","SwiftUI"]}"#,
            "ranker": #"{"score":82,"reasons":["Eight years of Swift on macOS"]}"#,
        ])
        let engine = JobMatchEngine(
            binary: binary, models: .init(extraction: "postings", ranking: "ranker"), runner: runner, jobs: ScriptedJobs([]))
        let posting = try await engine.extractPosting("Lumen Labs is hiring a Senior Swift Engineer.")
        #expect(posting == .init(title: "Senior Swift Engineer", company: "Lumen Labs", skills: ["Swift", "SwiftUI"]))
        let match = try await engine.rank(posting, against: "Eight years of Swift.")
        #expect(match == .init(score: 82, reasons: ["Eight years of Swift on macOS"]))
        let asked = runner.calls.filter { $0.first == "complete" }
        #expect(asked.count == 2)
        #expect(asked.allSatisfy { $0.contains("--json-schema") })
        #expect(asked[0].contains("postings") && asked[1].contains("ranker"))
    }

    @Test("an answer that never conforms is an error with the validator's words, never a guess")
    func nonConforming() async {
        let runner = ScriptedRunner(answers: [:])
        let engine = JobMatchEngine(binary: binary, runner: runner, jobs: ScriptedJobs([]))
        await #expect(throws: KitCallError.nonConforming(errors: ["/: the answer is not a JSON object"], text: "mock response")) {
            _ = try await engine.extractPosting("anything")
        }
    }

    @Test("a binary older than structured output is said, naming the date it needs")
    func olderBinary() async {
        let runner = ScriptedRunner(answers: [:], schema: "2026-11-01")
        let engine = JobMatchEngine(binary: binary, runner: runner, jobs: ScriptedJobs([]))
        await #expect(throws: KitUnavailable(feature: .structuredOutput, binarySchema: "2026-11-01")) {
            _ = try await engine.extractPosting("anything")
        }
        #expect(!runner.calls.contains { $0.first == "complete" })
    }

    @Test("a cover letter is grounded in the named collection")
    func grounded() async throws {
        let runner = ScriptedRunner(answers: [:])
        let engine = JobMatchEngine(binary: binary, models: .init(writing: "writer"), runner: runner, jobs: ScriptedJobs([]))
        let letter = try await engine.generateApplication(
            for: .init(title: "Senior Swift Engineer", company: "Lumen Labs", skills: []), groundedIn: "resume")
        #expect(letter == "Dear Lumen Labs,")
        let asked = try #require(runner.calls.last)
        #expect(Array(asked.prefix(5)) == ["complete", "--rag", "resume", "-m", "writer"])
        #expect(asked.dropLast().last == "--")
    }

    @Test("a search runs as a task and says its plan, its rounds and how it ended")
    func search() async {
        let jobs = ScriptedJobs([
            #"{"type":"task_started","task_id":"task-1"}"#,
            #"{"type":"task_plan","round":{"round":0,"outcome":"in_flight"}}"#,
            #"{"type":"task_plan","plan":"Search the saved postings.","round":{"round":0,"outcome":"completed"}}"#,
            #"{"type":"task_round","round":{"round":1,"outcome":"in_flight"}}"#,
            #"{"type":"task_round","round":{"round":1,"outcome":"completed"}}"#,
            #"{"type":"task_finished","status":"done","reason":"the model reported the task done"}"#,
        ])
        let engine = JobMatchEngine(binary: binary, models: .init(searching: "searcher"), runner: ScriptedRunner(answers: [:]), jobs: jobs)
        var said: [JobMatchEngine.SearchProgress] = []
        for await progress in engine.searchJobs("Find Swift roles") { said.append(progress) }
        #expect(said == [.planned("Search the saved postings."), .round(1), .finished(status: "done", reason: "the model reported the task done")])
        #expect(jobs.started.first == ["task", "run", "--output-format", "stream-json", "-m", "searcher", "--", "Find Swift roles"])
    }
}

/// The engine over a real `apogee` on its scripted mock backend, in a
/// throwaway `APOGEE_HOME`: the same backends the guide's examples register.
@Suite(
    "JobMatchEngine on a real binary",
    .enabled(if: realBinary != nil, "no APOGEE_EXAMPLE_BINARY and no apogee in ~/.local/bin: the real-binary pass is skipped"),
    .timeLimit(.minutes(1)))
struct JobMatchEngineRealBinaryTests {
    @Test("extract, rank, ground and search against the mock backend")
    func endToEnd() async throws {
        let binary = try #require(realBinary)
        let sandbox = FileManager.default.temporaryDirectory.appendingPathComponent("job-match-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: sandbox) }
        let home = sandbox.appendingPathComponent("home")
        try FileManager.default.createDirectory(at: home, withIntermediateDirectories: true)
        let spawner = HomeSpawner(environment: ["APOGEE_HOME": home.path, "APOGEE_NO_UPDATE_CHECK": "1"])
        let scripts = [
            "postings": #"{"turns":[{"text":"{\"title\":\"Senior Swift Engineer\",\"company\":\"Lumen Labs\",\"skills\":[\"Swift\",\"SwiftUI\",\"macOS\"]}"}]}"#,
            "ranker": #"{"turns":[{"text":"{\"score\":82,\"reasons\":[\"Eight years of Swift on macOS\",\"Led a SwiftUI team\"]}"}]}"#,
            "writer": #"{"turns":[{"text":"Dear Lumen Labs, {{system}}"}]}"#,
            "searcher": #"{"turns":[{"text":"Plan: search the saved postings."},{"text":"Found 3 Swift roles.\nTASK STATUS: DONE"}]}"#,
        ]
        try "Taylor has shipped Swift apps on macOS for eight years.\n".write(
            to: sandbox.appendingPathComponent("resume.md"), atomically: true, encoding: .utf8)
        var setup = [["config", "init"]]
        for (name, script) in scripts.sorted(by: { $0.key < $1.key }) {
            let path = sandbox.appendingPathComponent("\(name).json")
            try script.write(to: path, atomically: true, encoding: .utf8)
            setup.append(["config", "add-backend", name, "--type", "mock", "--model-path", path.path])
        }
        setup.append(["embed", "ingest", "-q", "resume", sandbox.appendingPathComponent("resume.md").path])
        for arguments in setup {
            let run = try await spawner.capture(ChildCommand(executable: binary, arguments: arguments), timeout: .seconds(30))
            try #require(run.exit.succeeded, "apogee \(arguments.joined(separator: " ")): \(run.stderrTail.text)")
        }

        let engine = JobMatchEngine(
            binary: binary, models: .init(extraction: "postings", ranking: "ranker", writing: "writer", searching: "searcher"),
            runner: ReadRunner(spawner: spawner), jobs: JobStarter(spawner: spawner, folder: sandbox, registry: ChildRegistry()))
        let posting = try await engine.extractPosting("Lumen Labs is hiring a Senior Swift Engineer.")
        #expect(posting.company == "Lumen Labs" && posting.skills.contains("SwiftUI"))
        let match = try await engine.rank(posting, against: "Eight years of Swift.")
        #expect(match.score == 82)
        let letter = try await engine.generateApplication(for: posting, groundedIn: "resume")
        #expect(letter.hasPrefix("Dear Lumen Labs,") && letter.contains("eight years"))
        var said: [JobMatchEngine.SearchProgress] = []
        for await progress in engine.searchJobs("Find Swift roles") { said.append(progress) }
        #expect(said.first == .planned("Plan: search the saved postings."))
        #expect(said.contains(.round(1)))
        if case .finished(let status, _)? = said.last { #expect(status == "done") } else { Issue.record("no end: \(said)") }
    }
}

/// `APOGEE_EXAMPLE_BINARY` when set, else the first install in ~/.local/bin.
private let realBinary: URL? = {
    if let named = ProcessInfo.processInfo.environment["APOGEE_EXAMPLE_BINARY"], !named.isEmpty {
        return URL(fileURLWithPath: named)
    }
    return ["apogee", "apogee-dev"]
        .map { FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(".local/bin/\($0)") }
        .first { FileManager.default.isExecutableFile(atPath: $0.path) }
}()

/// Real processes with the throwaway home laid over the environment.
struct HomeSpawner: ChildSpawner {
    let environment: [String: String]

    func spawn(_ command: ChildCommand) throws -> any RunningChild {
        var command = command
        command.environment.merge(environment) { mine, _ in mine }
        return try ProcessSpawner().spawn(command)
    }
}

/// Answers `complete` by its backend (`-m`), else as the plain mock does,
/// and says the schema date it was given.
final class ScriptedRunner: CommandRunning, @unchecked Sendable {
    let answers: [String: String]
    let schema: String
    private let lock = NSLock()
    private var recorded: [[String]] = []

    init(answers: [String: String], schema: String = "2026-12-05") {
        (self.answers, self.schema) = (answers, schema)
    }

    var calls: [[String]] { lock.withLock { recorded } }

    func read(binary: URL, _ arguments: [String]) async -> ReadOutcome {
        lock.withLock { recorded.append(arguments) }
        let backend = arguments.firstIndex(of: "-m").map { arguments[$0 + 1] } ?? ""
        let document: String
        if let json = answers[backend] {
            document = #"{"attempts":1,"conforms":true,"errors":[],"json":\#(json),"text":"\#(json.replacingOccurrences(of: "\"", with: "\\\""))"}"#
        } else {
            document = #"{"attempts":2,"conforms":false,"errors":["/: the answer is not a JSON object"],"text":"mock response"}"#
        }
        return .document(ReadDocument(text: document)!)
    }

    func command(binary: URL, _ arguments: [String]) async -> CommandOutcome {
        lock.withLock { recorded.append(arguments) }
        if arguments == ["__machine-schema"] {
            return .done(stdout: #"{"$defs":{},"x-apogee":{"protocol_version":1,"schema":"\#(schema)"}}"#)
        }
        return .done(stdout: "Dear Lumen Labs,\n")
    }
}

/// A job starter whose one job says `lines` and ends well.
final class ScriptedJobs: JobStarting, @unchecked Sendable {
    let lines: [String]
    private let lock = NSLock()
    private var recorded: [[String]] = []

    init(_ lines: [String]) { self.lines = lines }

    var started: [[String]] { lock.withLock { recorded } }

    func startJob(binary: URL, arguments: [String], streaming: Bool, folder: URL?) -> any JobRunning {
        lock.withLock { recorded.append(arguments) }
        return ScriptedJob(lines: lines)
    }
}

final class ScriptedJob: JobRunning {
    let updates: AsyncStream<JobUpdate>

    init(lines: [String]) {
        updates = AsyncStream { continuation in
            for line in lines { continuation.yield(.event(JobEvent.decode(line: line))) }
            continuation.yield(.ended(JobEnd(exit: ChildExit(reason: .exited, status: 0), stderrTail: BoundedTail(), interrupted: false)))
            continuation.finish()
        }
    }

    func stop(grace: Duration) async {}
}
