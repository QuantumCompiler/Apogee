import BusinessJobs
import BusinessReads
import DataProtocol
import Foundation
import Testing

@testable import PresentationTasks

/// Tasks on a server (GUI 7c, the CLI's 59e): a new task runs in a folder on
/// the server, never one of this Mac's; a task the list says runs and no run
/// follows is followed again from its log -- after a drop, or one another
/// device started -- and never on this Mac.
@Suite("Tasks on a server", .timeLimit(.minutes(1)))
@MainActor
struct TasksOnServerTests {
    static let server = URL(string: "apogee-server://studio")!
    static let live = #"{"data":[{"goal":"say hello","id":"task-2","interrupted":false,"rounds_budget":2,"rounds_used":0,"status":"running"},{"goal":"done","id":"task-1","interrupted":false,"rounds_budget":2,"rounds_used":2,"status":"done"}],"object":"list","total":2}"#
    static let done = #"{"data":[{"goal":"say hello","id":"task-2","interrupted":false,"rounds_budget":2,"rounds_used":2,"status":"done"}],"object":"list","total":1}"#

    @Test("a new task runs in the path typed on the server, or the server's first workspace; the sheet says why not this Mac's")
    func folderOnTheServer() async {
        let runner = ScriptedRunner()
        runner.reading(["task", "list"], #"{"object":"list","data":[],"total":0}"#)
        let jobs = ScriptedJobs([ScriptedJob(), ScriptedJob()])
        let model = TasksViewModel(runner: runner, starter: jobs)
        await model.connect(binary: Self.server)
        #expect(model.folderNote?.text.contains("a folder on the server") == true)
        model.form.goal = "tidy"
        model.serverFolder = " /srv/site "
        model.start()
        #expect(jobs.starts.first?.folder?.path == "/srv/site")
        #expect(model.serverFolder.isEmpty)
        model.form.goal = "again"
        model.start()
        #expect(jobs.starts.last?.folder == nil, "the server's first workspace")
    }

    @Test("a task running on the server with no run of the app's is followed again from its log, once")
    func followsAgain() async {
        let runner = ScriptedRunner()
        runner.reading(["task", "list"], Self.live)
        let follow = ScriptedJob()
        let jobs = ScriptedJobs([follow])
        let model = TasksViewModel(runner: runner, starter: jobs)
        await model.connect(binary: Self.server)
        #expect(jobs.starts.map(\.arguments) == [["task", "attach", "--output-format", "stream-json", "--", "task-2"]])
        #expect(model.inFlight("task-2"), "its row runs from the click on")
        await model.appeared()
        #expect(jobs.starts.count == 1, "a follow in flight is not started again")
        follow.say(.event(JobEvent.decode(line: #"{"type":"task_attached","task_id":"task-2","status":"running","seq":0}"#)))
        runner.reading(["task", "list"], Self.done)
        follow.end()
        #expect(await eventually { !model.inFlight("task-2") })
        #expect(model.run(for: "task-2") != nil)
    }

    @Test("a follow that ends with the connection still down is not started again until the list is read afresh")
    func noLoopWhileDown() async throws {
        let runner = ScriptedRunner()
        runner.reading(["task", "list"], Self.live)
        let lost = ScriptedJob()
        let again = ScriptedJob()
        let jobs = ScriptedJobs([lost, again])
        let model = TasksViewModel(runner: runner, starter: jobs)
        await model.connect(binary: Self.server)
        lost.end(status: 0)
        #expect(await eventually { !model.inFlight("task-2") })
        try await Task.sleep(for: .milliseconds(50))
        #expect(jobs.starts.count == 1, "its own end reads the list but follows nothing")
        // The connection back: the place reads again and follows it.
        await model.appeared()
        #expect(jobs.starts.count == 2)
    }

    @Test("on this Mac a running task is a read, never followed: the app's runs are its own children")
    func neverHere() async {
        let runner = ScriptedRunner()
        runner.reading(["task", "list"], Self.live)
        let jobs = ScriptedJobs([])
        let model = TasksViewModel(runner: runner, starter: jobs)
        await model.connect(binary: TasksViewModelTests.binary)
        #expect(jobs.starts.isEmpty)
        #expect(model.folderNote == nil)
    }
}
