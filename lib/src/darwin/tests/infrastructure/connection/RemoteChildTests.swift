import Foundation
import InfrastructureConnection
import InfrastructureProcess
import Testing

/// Waits up to five seconds for `condition`.
func until(_ condition: @Sendable () -> Bool) async -> Bool {
    let deadline = ContinuousClock.now + .seconds(5)
    while ContinuousClock.now < deadline {
        if condition() { return true }
        try? await Task.sleep(for: .milliseconds(5))
    }
    return condition()
}

/// Every line a child writes, to its end.
func collect(_ child: any RunningChild) async -> [String] {
    var kept: [String] = []
    for await line in child.lines { kept.append(line) }
    return kept
}

let server = ServerEndpoint(host: "studio.local", port: 8080, pin: "sha256//pin", token: "apd_" + String(repeating: "a", count: 64))
let anywhere = URL(fileURLWithPath: "/ignored/apogee")
let quick = ReconnectPolicy(attempts: 2, delay: .milliseconds(1))

func chat(_ more: [String] = []) -> ChildCommand {
    ChildCommand(
        executable: anywhere,
        arguments: ["chat", "--output-format", "stream-json", "--input-format", "stream-json", "--tools"] + more)
}

func type(_ line: String) -> String? { object(line)["type"] as? String }

@Suite("RemoteChild: a session over the machine WebSocket")
struct RemoteSessionTests {
    @Test("net_connect carries the launch, a set line what net_connect does not take; lines carry line_id; net_end ends it")
    func connectsWritesAndEnds() async throws {
        let channel = ScriptedChannel { line, channel in
            if type(line) == "net_connect" {
                channel.say(#"{"type":"session","protocol_version":1,"seq":1}"#, #"{"type":"net_connected","session":"s1","last_seq":1}"#)
            }
            if type(line) == "net_end" { channel.finish(.closed(reason: "the session ended")) }
        }
        let transport = ScriptedTransport(channels: [.success(channel)])
        let child = try RemoteSpawner(endpoint: server, transport: transport, policy: quick)
            .spawn(chat(["-m", "claude", "-t", "0.2"]))
        #expect(child.processIdentifier == nil)
        #expect(await until { channel.sent.count >= 2 })
        let connect = object(channel.sent[0])
        #expect(connect["type"] as? String == "net_connect")
        #expect(connect["session"] as? String == "new")
        #expect(connect["command"] as? String == "chat")
        #expect(connect["model"] as? String == "claude")
        #expect(connect["cwd"] == nil, "a run works in the server's own folder, never a path of this Mac's")
        let set = object(channel.sent[1])
        #expect(set["type"] as? String == "set")
        #expect(set["temperature"] as? String == "0.2")
        try child.write(Data(#"{"type":"user","text":"hi"}"#.utf8 + [10]))
        #expect(await until { channel.sent.count >= 3 })
        let user = object(channel.sent[2])
        #expect(user["type"] as? String == "user")
        #expect((user["line_id"] as? String)?.isEmpty == false)
        child.interrupt()
        #expect(await until { channel.sent.contains { type($0) == "cancel" } })
        child.closeInput()
        #expect(await child.waitForExit() == ChildExit(reason: .exited, status: 0))
        #expect(await collect(child) == [#"{"type":"session","protocol_version":1,"seq":1}"#])
        #expect(transport.endpoints.allSatisfy { $0.token == server.token }, "the token travels as the endpoint's bearer, never a URL")
    }

    @Test("a drop mid-turn reattaches after its cursor: nothing lost or doubled, the unsure line resent under its line_id")
    func dropAndReattach() async throws {
        let first = ScriptedChannel { line, channel in
            if type(line) == "net_connect" {
                channel.say(
                    #"{"type":"session","seq":1}"#, #"{"type":"net_connected","session":"s1","last_seq":1}"#,
                    #"{"type":"answer_start","seq":2}"#, #"{"type":"answer_delta","text":"He","seq":3}"#)
            }
        }
        let second = ScriptedChannel { line, channel in
            if type(line) == "net_connect" {
                channel.say(
                    #"{"type":"answer_delta","text":"He","seq":3}"#, #"{"type":"answer_delta","text":"llo","seq":4}"#,
                    #"{"type":"net_connected","session":"s1","last_seq":4}"#)
            }
            if type(line) == "net_end" { channel.finish(.closed(reason: "the session ended")) }
        }
        let transport = ScriptedTransport(channels: [.success(first), .success(second)])
        let child = try RemoteSpawner(endpoint: server, transport: transport, policy: quick).spawn(chat())
        let reading = Task { await collect(child) }
        #expect(await until { first.sent.count == 1 })
        try await Task.sleep(for: .milliseconds(50))
        try child.write(Data(#"{"type":"answer","choice":"yes"}"#.utf8))
        #expect(await until { first.sent.count == 2 })
        let sentID = object(first.sent[1])["line_id"] as? String
        first.finish(.dropped("the network went away"))
        try #require(await until { second.sent.count >= 2 })
        let reconnect = object(second.sent[0])
        #expect(reconnect["session"] as? String == "s1")
        #expect(reconnect["after"] as? Int == 3)
        #expect(object(second.sent[1])["line_id"] as? String == sentID, "resent under the id it was given")
        child.closeInput()
        #expect(await child.waitForExit() == ChildExit(reason: .exited, status: 0))
        let lines = await reading.value
        #expect(lines.map { object($0)["seq"] as? Int } == [1, 2, 3, 4])
    }

    @Test("GUI 7b: a device's offer is declared again after a reattach -- the server withdrew it at the drop -- and a withdrawal is not")
    func declaresAgainAfterReattach() async throws {
        let first = ScriptedChannel { line, channel in
            if type(line) == "net_connect" {
                channel.say(#"{"type":"session","seq":1}"#, #"{"type":"net_connected","session":"s1","last_seq":1}"#)
            }
        }
        let second = ScriptedChannel { line, channel in
            if type(line) == "net_connect" {
                channel.say(#"{"type":"net_connected","session":"s1","last_seq":2}"#)
            }
            if type(line) == "net_end" { channel.finish(.closed(reason: "the session ended")) }
        }
        let transport = ScriptedTransport(channels: [.success(first), .success(second)])
        let child = try RemoteSpawner(endpoint: server, transport: transport, policy: quick).spawn(chat())
        let reading = Task { await collect(child) }
        #expect(await until { first.sent.count == 1 })
        try await Task.sleep(for: .milliseconds(50))
        try child.write(Data(#"{"type":"tools","grant":"project","tools":[{"name":"read_file"}]}"#.utf8 + [10]))
        #expect(await until { first.sent.count == 2 })
        let declaredID = object(first.sent[1])["line_id"] as? String
        // An event read: the declaration is no longer unsure, so only the
        // device's own memory of it brings it back.
        first.say(#"{"type":"notice","text":"laptop offers 1 tool","seq":2}"#)
        try await Task.sleep(for: .milliseconds(50))
        first.finish(.dropped("the network went away"))
        try #require(await until { second.sent.count >= 2 })
        let again = object(second.sent[1])
        #expect(again["type"] as? String == "tools")
        #expect((again["tools"] as? [Any])?.count == 1)
        #expect(again["line_id"] as? String != declaredID, "a new line, never taken for the one the server already read")
        // A withdrawal is what the server holds already after a drop.
        try child.write(Data(#"{"type":"tools","grant":"project","tools":[]}"#.utf8 + [10]))
        #expect(await until { second.sent.count >= 3 })
        child.closeInput()
        #expect(await child.waitForExit() == ChildExit(reason: .exited, status: 0))
        _ = await reading.value
    }

    @Test("a connection that cannot be had back ends the run disconnected -- never a crash, never a success")
    func disconnected() async throws {
        let channel = ScriptedChannel { line, channel in
            if type(line) == "net_connect" { channel.say(#"{"type":"net_connected","session":"s1","last_seq":0}"#) }
        }
        let transport = ScriptedTransport(channels: [.success(channel)])
        let child = try RemoteSpawner(endpoint: server, transport: transport, policy: quick).spawn(chat())
        #expect(await until { !channel.sent.isEmpty })
        channel.finish(.dropped("gone"))
        let exit = await child.waitForExit()
        #expect(exit == ChildExit(reason: .disconnected, status: 0))
        #expect(!exit.succeeded)
        #expect(child.stderrTail.text.contains("lost the connection to studio.local:8080"))
        #expect(transport.opened == 3, "the first, then the policy's two tries")
    }

    @Test("a launch the server refuses ends in the server's words")
    func refused() async throws {
        let channel = ScriptedChannel { line, channel in
            if type(line) == "net_connect" {
                channel.say(#"{"type":"net_refused","reason":"this server runs at most 16 network sessions at once"}"#)
            }
        }
        let child = try RemoteSpawner(endpoint: server, transport: ScriptedTransport(channels: [.success(channel)]), policy: quick)
            .spawn(chat())
        #expect(await child.waitForExit() == ChildExit(reason: .exited, status: 1))
        #expect(child.stderrTail.lastLine == "this server runs at most 16 network sessions at once")
    }

    @Test("a server presenting another pin is refused at once, nothing sent, never retried")
    func wrongPin() async throws {
        let transport = ScriptedTransport(channels: [.failure(.wrongPin(expected: "sha256//pin", presented: "sha256//other"))])
        let child = try RemoteSpawner(endpoint: server, transport: transport, policy: quick).spawn(chat())
        #expect(await child.waitForExit() == ChildExit(reason: .disconnected, status: 0))
        #expect(child.stderrTail.text.contains("presented the pin"))
        #expect(transport.opened == 1)
    }

    @Test("terminate leaves the session running at the server: net_leave, never net_end")
    func leaves() async throws {
        let channel = ScriptedChannel { line, channel in
            if type(line) == "net_connect" { channel.say(#"{"type":"net_connected","session":"s1","last_seq":0}"#) }
        }
        let child = try RemoteSpawner(endpoint: server, transport: ScriptedTransport(channels: [.success(channel)]), policy: quick)
            .spawn(chat())
        #expect(await until { !channel.sent.isEmpty })
        try await Task.sleep(for: .milliseconds(30))
        child.terminate()
        #expect(await child.waitForExit() == ChildExit(reason: .signalled, status: SIGTERM))
        #expect(channel.sent.contains { type($0) == "net_leave" })
        #expect(!channel.sent.contains { type($0) == "net_end" })
    }

    @Test("a resumed chat attaches by its id; what it cannot carry is refused, never dropped")
    func resumeAndRefusals() async throws {
        let channel = ScriptedChannel()
        let transport = ScriptedTransport(channels: [.success(channel)])
        let spawner = RemoteSpawner(endpoint: server, transport: transport, policy: quick)
        let child = try spawner.spawn(chat(["--resume", "20261129-101500-a1b2", "-m", "claude"]))
        #expect(await until { !channel.sent.isEmpty })
        #expect(object(channel.sent[0])["session"] as? String == "20261129-101500-a1b2")
        child.terminate()
        #expect(throws: ChildError.self) { try spawner.spawn(chat(["--orchestrate"])) }
        var withVariables = chat()
        withVariables.environment = ["APOGEE_HOME": "/tmp/x"]
        #expect(throws: ChildError.self) { try spawner.spawn(withVariables) }
    }
}

@Suite("RemoteChild: reads, commands and jobs through the door")
struct RemoteDoorTests {
    @Test("a read runs through POST /v1/harness/run: its argv and stdin, its stdout as lines, its stderr tail and exit")
    func run() async throws {
        let transport = ScriptedTransport()
        transport.answer = { _ in
            answer(200, #"{"object":"harness.run","exit":0,"stdout":"{\"object\":\"list\"}\n","stderr_tail":"apogee models: note\n","timed_out":false}"#)
        }
        let spawner = RemoteSpawner(endpoint: server, transport: transport, policy: quick)
        let run = try await spawner.capture(
            ChildCommand(executable: anywhere, arguments: ["models", "list", "--output-format", "json"]), timeout: .seconds(5),
            input: Data("secret-on-stdin".utf8))
        #expect(run.exit.succeeded)
        #expect(run.stdout == #"{"object":"list"}"#)
        #expect(run.stderrTail.text == "apogee models: note\n")
        let request = try #require(transport.requests.first)
        #expect(request.path == "/v1/harness/run")
        #expect(object(request.body)["argv"] as? [String] == ["models", "list", "--output-format", "json"])
        #expect(object(request.body)["stdin"] as? String == "secret-on-stdin")
    }

    @Test("a refusal is the server's words, a failed exit")
    func refusedRun() async throws {
        let transport = ScriptedTransport()
        transport.answer = { _ in
            answer(403, #"{"error":{"message":"refused: 'reset' -- deletes the data directory","type":"refused_remotely"}}"#)
        }
        let run = try await RemoteSpawner(endpoint: server, transport: transport, policy: quick).capture(
            ChildCommand(executable: anywhere, arguments: ["reset"]), timeout: .seconds(5))
        #expect(run.exit == ChildExit(reason: .exited, status: 1))
        #expect(run.stderrTail.lastLine == "refused: 'reset' -- deletes the data directory")
    }

    @Test("a job follows its events: a relay's notices as lines, its house-voice notes as error lines, net_exit its end")
    func job() async throws {
        let transport = ScriptedTransport()
        transport.answer = { exchange in
            exchange.path == "/v1/harness/jobs" ? answer(202, #"{"job_id":"job_1","object":"harness.job"}"#) : answer(404, "")
        }
        transport.events = { _ in
            .success([
                #"{"type":"job","verb":"video generate","relay":true,"seq":1}"#,
                #"{"type":"notice","text":"rendering","seq":2}"#,
                #"{"type":"notice","text":"apogee video generate: wrote heron.mp4","seq":3}"#,
                #"{"type":"net_exit","code":0,"stderr_tail":"apogee video generate: wrote heron.mp4\n","seq":4}"#,
            ])
        }
        let child = try RemoteSpawner(endpoint: server, transport: transport, policy: quick).spawn(
            ChildCommand(executable: anywhere, arguments: ["video", "generate", "a heron"], framesErrors: true))
        let errors = Task { var kept: [String] = []; for await line in child.errorLines! { kept.append(line) }; return kept }
        child.closeInput()
        #expect(await collect(child) == ["rendering"])
        #expect(await child.waitForExit() == ChildExit(reason: .exited, status: 0))
        #expect(await errors.value == ["apogee video generate: wrote heron.mp4"])
        #expect(transport.requests.map(\.path) == ["/v1/harness/jobs", "/v1/harness/jobs/job_1/events"])
    }

    @Test("a command the door runs as a job is run as one; Stop is the door's interrupt")
    func runsAsJobAndStop() async throws {
        let transport = ScriptedTransport()
        transport.answer = { exchange in
            switch exchange.path {
            case "/v1/harness/run": answer(409, #"{"error":{"message":"runs as a job","type":"runs_as_job"}}"#)
            case "/v1/harness/jobs": answer(202, #"{"job_id":"job_2"}"#)
            default: answer(200, "{}")
            }
        }
        transport.events = { _ in .success([]) }
        let child = try RemoteSpawner(endpoint: server, transport: transport, policy: ReconnectPolicy(attempts: 50, delay: .milliseconds(5)))
            .spawn(ChildCommand(executable: anywhere, arguments: ["models", "pull", "x"]))
        child.closeInput()
        #expect(await until { transport.requests.contains { $0.path == "/v1/harness/jobs/job_2/events" } })
        child.interrupt()
        #expect(await until { transport.requests.contains { $0.method == "DELETE" && $0.path == "/v1/harness/jobs/job_2" } })
    }
}
