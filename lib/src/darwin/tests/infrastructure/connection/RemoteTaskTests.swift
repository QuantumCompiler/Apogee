import Foundation
import InfrastructureConnection
import InfrastructureProcess
import Testing

/// A task on a server (GUI 7c, the CLI's 59e): `task run` and `task resume`
/// are started by the command door as a served task, followed over the
/// machine connection with `net_attach` from the last `seq` held -- again
/// after a drop -- and `task attach` follows one any device started.
@Suite("RemoteChild: a served task")
struct RemoteTaskTests {
    static let attached = #"{"type":"task_attached","task_id":"task-1","after":0,"status":"running","live":true,"seq":0}"#

    @Test("task run starts a served task in the folder named, then follows it with net_attach to the stream's end")
    func runFollows() async throws {
        let channel = ScriptedChannel { line, channel in
            if type(line) == "net_attach" {
                channel.say(Self.attached, #"{"type":"task_started","task_id":"task-1","seq":1}"#, #"{"type":"task_finished","task_id":"task-1","status":"done","seq":2}"#)
                channel.finish(.closed(reason: "the task's stream ended"))
            }
        }
        let transport = ScriptedTransport(channels: [.success(channel)])
        transport.answer = { exchange in
            exchange.path == "/v1/harness/jobs"
                ? answer(202, #"{"object":"harness.task","task_id":"task-1","attach":{"type":"net_attach","task_id":"task-1","after":0}}"#)
                : answer(404, "")
        }
        let child = try RemoteSpawner(endpoint: server, transport: transport, policy: quick).spawn(
            ChildCommand(
                executable: anywhere, arguments: ["task", "run", "--output-format", "stream-json", "--", "tidy"],
                workingDirectory: URL(fileURLWithPath: "/srv/site", isDirectory: true), framesErrors: true))
        child.closeInput()
        let lines = await collect(child)
        #expect(await child.waitForExit() == ChildExit(reason: .exited, status: 0))
        #expect(lines.compactMap { type($0) } == ["task_attached", "task_started", "task_finished"])
        let start = object(transport.requests.first?.body)
        #expect(start["cwd"] as? String == "/srv/site", "the task's folder on the server")
        let attach = object(channel.sent[0])
        #expect(attach["task_id"] as? String == "task-1")
        #expect(attach["after"] as? Int == 0)
    }

    @Test("a drop while following attaches again after the last seq held: nothing lost or doubled")
    func dropAndFollowAgain() async throws {
        let first = ScriptedChannel { line, channel in
            if type(line) == "net_attach" {
                channel.say(Self.attached, #"{"type":"task_round","task_id":"task-1","seq":1}"#, #"{"type":"task_round","task_id":"task-1","seq":2}"#)
                channel.finish(.dropped("the network went away"))
            }
        }
        let second = ScriptedChannel { line, channel in
            if type(line) == "net_attach" {
                channel.say(#"{"type":"task_round","task_id":"task-1","seq":2}"#, #"{"type":"task_finished","task_id":"task-1","seq":3}"#)
                channel.finish(.closed(reason: "the task's stream ended"))
            }
        }
        let transport = ScriptedTransport(channels: [.success(first), .success(second)])
        let child = try RemoteSpawner(endpoint: server, transport: transport, policy: quick).spawn(
            ChildCommand(executable: anywhere, arguments: ["task", "attach", "--output-format", "stream-json", "--", "task-1"], framesErrors: true))
        child.closeInput()
        let lines = await collect(child)
        #expect(await child.waitForExit() == ChildExit(reason: .exited, status: 0))
        #expect(lines.compactMap { object($0)["seq"] as? Int } == [0, 1, 2, 3])
        #expect(object(second.sent[0])["after"] as? Int == 2)
        #expect(transport.requests.isEmpty, "task attach is the machine connection's alone")
    }

    @Test("a follow that cannot be had back ends disconnected, the task running on at the server; Stop leaves it running")
    func lostAndLeft() async throws {
        let transport = ScriptedTransport(channels: [])
        let lost = try RemoteSpawner(endpoint: server, transport: transport, policy: quick).spawn(
            ChildCommand(executable: anywhere, arguments: ["task", "attach", "--", "task-1"], framesErrors: true))
        lost.closeInput()
        #expect(await lost.waitForExit().reason == .disconnected)
        #expect(lost.stderrTail.text.contains("the task runs on at the server"))

        let channel = ScriptedChannel { line, channel in
            if type(line) == "net_attach" { channel.say(Self.attached) }
            if type(line) == "net_leave" { channel.finish(.closed(reason: "")) }
        }
        let left = try RemoteSpawner(endpoint: server, transport: ScriptedTransport(channels: [.success(channel)]), policy: quick).spawn(
            ChildCommand(executable: anywhere, arguments: ["task", "attach", "--", "task-1"], framesErrors: true))
        left.closeInput()
        #expect(await until { channel.sent.count == 1 })
        left.interrupt()
        #expect(await left.waitForExit() == ChildExit(reason: .signalled, status: SIGTERM))
        #expect(channel.sent.map { type($0) } == ["net_attach", "net_leave"], "the follow stops; nothing of the task is touched")
    }

    @Test("a task nobody can find is the server's refusal, a failed exit")
    func refused() async throws {
        let channel = ScriptedChannel { line, channel in
            if type(line) == "net_attach" { channel.say(#"{"type":"net_refused","reason":"no task named task-9"}"#) }
        }
        let child = try RemoteSpawner(endpoint: server, transport: ScriptedTransport(channels: [.success(channel)]), policy: quick).spawn(
            ChildCommand(executable: anywhere, arguments: ["task", "attach", "--", "task-9"], framesErrors: true))
        child.closeInput()
        #expect(await child.waitForExit() == ChildExit(reason: .exited, status: 1))
        #expect(child.stderrTail.text.contains("no task named task-9"))
    }
}
