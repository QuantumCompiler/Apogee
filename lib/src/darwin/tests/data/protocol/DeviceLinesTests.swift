import DataProtocol
import Foundation
import Testing

/// The CLI's 60b wire as the real binary speaks it, recorded by
/// scripts/capture-device-fixture.sh: the device child's own stream, and a
/// session that announces device tools.
private func recorded(_ name: String) throws -> [ProtocolEvent] {
    let url = URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("Fixtures/\(name)")
    return try String(contentsOf: url, encoding: .utf8).split(separator: "\n").map { EventDecoder.decode(line: String($0)) }
}

@Suite("Device lines (GUI 7b)")
struct DeviceLinesTests {
    @Test("the session that takes device tools says so: capabilities.device_tools, and the lines it accepts")
    func announced() throws {
        let events = try recorded("device-session.jsonl")
        guard case .session(let info) = events.first?.kind else {
            Issue.record("the first event is not the session")
            return
        }
        #expect(info.capabilities?.deviceTools == true)
        #expect(info.capabilities?.accepts.contains("tools") == true)
        #expect(info.capabilities?.accepts.contains("tool_result") == true)
        // A session that never announced them reads false, never guessed.
        let older = try recorded("mock-actor.jsonl")
        guard case .session(let plain) = older.first?.kind else { return }
        #expect(plain.capabilities?.deviceTools == false)
    }

    @Test("a tool_request is read as a device call: its id, the device, the tool's own name and its arguments")
    func request() throws {
        let events = try recorded("device-session.jsonl")
        let calls = events.compactMap(DeviceCall.init)
        #expect(calls.count == 1)
        let call = try #require(calls.first)
        #expect(call.callID == "dt-1")
        #expect(call.device == "local")
        #expect(call.name == "read_file")
        #expect(call.arguments["path"]?.stringValue == "notes.md")
        #expect(call.target == "notes.md")
        // Tolerated as before: an app that does not read it sees an unknown event.
        let event = try #require(events.first { $0.type == "tool_request" })
        #expect(event.kind == .unknown(type: "tool_request"))
        #expect(event.turn == 1)
        // Nothing else is a call.
        #expect(DeviceCall(EventDecoder.decode(line: #"{"type":"tool_request","name":"read_file"}"#)) == nil)
        #expect(DeviceCall(EventDecoder.decode(line: #"{"type":"notice","text":"x"}"#)) == nil)
    }

    @Test("a tool_cancel names the call it stops")
    func cancel() {
        let event = EventDecoder.decode(line: #"{"type":"tool_cancel","call_id":"dt-3","device":"laptop"}"#)
        #expect(DeviceCancel(event)?.callID == "dt-3")
        #expect(DeviceCancel(EventDecoder.decode(line: #"{"type":"tool_cancel"}"#)) == nil)
    }

    @Test("the device child's stream: its declaration, each result, and its questions tied to their calls")
    func child() throws {
        let events = try recorded("device-child.jsonl")
        let declaration = try #require(events.first.flatMap(DeviceDeclaration.init))
        #expect(declaration.grant == "/Users/me/project")
        #expect(declaration.names.contains("read_file"))
        #expect(declaration.names.contains("run_command"))
        #expect(declaration.names.count == 12)
        #expect(declaration.permission(of: "read_file") == "read")
        #expect(declaration.permission(of: "write_file") != "read")
        #expect(declaration.permission(of: "nothing") == nil)

        let results = events.compactMap(DeviceResult.init)
        #expect(results.map(\.callID) == ["dt-1", "dt-2", "dt-3"])
        #expect(results[0].content == "- buy milk\n" && !results[0].isError)
        #expect(results[2].isError)
        let progress = events.compactMap(DeviceProgress.init)
        #expect(progress.map(\.callID) == ["dt-1", "dt-2"])
        #expect(progress.first?.text == "[tool] read_file")

        let questions = events.compactMap { if case .question(let q) = $0.kind { q } else { nil } }
        #expect(questions.map(\.callID) == ["dt-2", "dt-3"])
        #expect(questions.map(\.tool) == ["write_file", "run_command"])
        #expect(questions[0].detail?.contains("+- call home") == true)
    }

    @Test("the lines sent for a device, byte-stable: the offer, progress, a result, a request and a cancel")
    func lines() {
        let tool = JSONValue.object(["name": .string("read_file"), "runs": .string("device")])
        #expect(DriverLine.tools(grant: "project", tools: [tool]).encoded
            == #"{"type":"tools","grant":"project","tools":[{"name":"read_file","runs":"device"}]}"#)
        #expect(DriverLine.tools(grant: "project", tools: []).encoded == #"{"type":"tools","grant":"project","tools":[]}"#)
        #expect(DriverLine.toolProgress(callID: "dt-1", text: "[tool] read_file").encoded
            == #"{"type":"tool_progress","call_id":"dt-1","text":"[tool] read_file"}"#)
        #expect(DriverLine.toolResult(callID: "dt-1", content: "a\nb", isError: false).encoded
            == #"{"type":"tool_result","call_id":"dt-1","content":"a\nb","is_error":false}"#)
        #expect(DriverLine.toolRequest(callID: "dt-2", name: "write_file", arguments: .object(["path": .string("n.md")])).encoded
            == #"{"type":"tool_request","call_id":"dt-2","name":"write_file","arguments":{"path":"n.md"}}"#)
        #expect(DriverLine.toolCancel(callID: "dt-2").encoded == #"{"type":"tool_cancel","call_id":"dt-2"}"#)
    }
}
