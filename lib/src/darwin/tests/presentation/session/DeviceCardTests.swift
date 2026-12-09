import BusinessSession
import DataDiscovery
import DataProtocol
import Foundation
import PresentationSession
import Synchronization
import Testing

/// The device child's own stream, recorded (scripts/capture-device-fixture.sh).
private let deviceChild = fixtureStream("device-child")

/// `line` with this Mac's mark, as the device relay hands it on.
private func onThisMac(_ line: String, turn: Int = 1) -> SessionEvent {
    var fields = JSONValue.parse(line)!.objectValue!
    fields[DeviceMarks.onThisMac] = .bool(true)
    fields["turn"] = .number(Double(turn))
    return decoded(JSONValue.object(fields).serialized)
}

@Suite("This Mac's cards in the transcript (GUI 7b)")
struct DeviceCardTests {
    func started() -> Transcript {
        var transcript = Transcript()
        transcript.apply(decoded(fixtureStream("device-session")[0]))
        _ = transcript.userSent("Change my notes.")
        return transcript
    }

    @Test("the device child's question is a permission card marked On this Mac; a server's own card is not")
    func marked() throws {
        var transcript = started()
        transcript.apply(onThisMac(deviceChild[3]))
        guard case .permission(let card) = transcript.items.last?.content else {
            Issue.record("no permission card")
            return
        }
        #expect(card.onThisMac)
        #expect(card.question.tool == "write_file")
        #expect(PermissionCard.answers(card) == ["yes", "session", "no"], "always is never offered on this Mac's card")
        #expect(transcript.status == .waiting(turn: 1))
        let took = transcript.answered(transcript.standingCard!, with: ["yes"])
        #expect(took)

        var plain = started()
        let ownQuestion = mockActorLines.first { $0.contains(#""kind":"permission""#) }!
        plain.apply(decoded(ownQuestion))
        guard case .permission(let own) = plain.items.last?.content else { return }
        #expect(!own.onThisMac)
        #expect(PermissionCard.answers(own) == ["yes", "session", "always", "no"])
    }

    @Test("a revoked grant's notice closes this Mac's standing card unanswered, and is said")
    func closed() throws {
        var transcript = started()
        transcript.apply(onThisMac(deviceChild[3]))
        let card = try #require(transcript.standingCard)
        transcript.apply(decoded(#"{"type":"notice","text":"This Mac no longer offers project to studio.local.","closes_device_cards":true,"turn":1}"#))
        #expect(transcript.standingCard == nil)
        guard case .permission(let closed) = transcript.items.first(where: { $0.id == card })?.content else { return }
        #expect(closed.closed && closed.answer == nil)
        let took = transcript.answered(card, with: ["yes"])
        #expect(!took, "a closed card takes no answer")
        #expect(transcript.items.contains { $0.content == .notice("This Mac no longer offers project to studio.local.") })
    }

    @Test("a line of this Mac's tool is marked on this Mac; another's is the CLI's line as it was")
    func lines() {
        var transcript = started()
        transcript.apply(decoded(#"{"type":"tool_status","text":"[tool] device__laptop__read_file","turn":1,"on_this_mac":true}"#))
        transcript.apply(decoded(#"{"type":"tool_status","text":"[tool] read_file","turn":1}"#))
        guard case .activity(let activity) = transcript.items.last?.content else {
            Issue.record("no activity")
            return
        }
        #expect(activity.lines == ["[tool] device__laptop__read_file — on this Mac", "[tool] read_file"])
    }
}

/// A served session that asks for a grant: a scripted session, and the asks.
final class GrantingSession: GrantAsking, @unchecked Sendable {
    let base = ScriptedSession()
    let grantRequests: AsyncStream<GrantRequest>
    private let asks: AsyncStream<GrantRequest>.Continuation
    let decided = Mutex<[Bool]>([])
    var events: AsyncStream<SessionEvent> { base.events }

    init() { (grantRequests, asks) = AsyncStream.makeStream(of: GrantRequest.self) }

    func ask(_ request: GrantRequest) { asks.yield(request) }
    func decideGrant(allow: Bool) async -> String? {
        decided.withLock { $0.append(allow) }
        return nil
    }

    func send(user text: String) async throws -> Int { try await base.send(user: text) }
    func answer(_ text: String) async throws { try await base.answer(text) }
    func attach(path: String, graph: String?) async throws {}
    func detach(path: String) async throws {}
    func set(_ settings: RunSettings) async throws {}
    func compact() async throws {}
    func cancel() async throws {}
    func close() async {}
    func stop(grace: Duration) async { await base.stop(grace: grace) }
    func terminateNow() async {}
}

@MainActor
@Suite("The grant sheet (GUI 7b)")
struct GrantSheetTests {
    let request = GrantRequest(
        serverID: "S1", serverName: "studio.local", folder: URL(fileURLWithPath: "/Users/me/project"), refusal: nil)

    @Test("a served session's ask is the sheet; Allow and Not now are handed back, and the sheet goes")
    func asked() async throws {
        for allow in [true, false] {
            let session = GrantingSession()
            let model = SessionViewModel(starter: ScriptedStarter(sessions: [session]))
            model.start()
            session.base.emit(decoded(fixtureStream("device-session")[0]))
            session.ask(request)
            #expect(await eventually { model.grantRequest == request })
            #expect(model.grantRequest?.question == "Let studio.local work in project on this Mac?")
            await model.decideGrant(request, allow: allow)
            #expect(model.grantRequest == nil)
            #expect(session.decided.withLock { $0 } == [allow])
        }
    }

    @Test("a folder that can never be granted: the sheet says why, and Allow is never sent")
    func refused() async throws {
        let session = GrantingSession()
        let model = SessionViewModel(starter: ScriptedStarter(sessions: [session]))
        model.start()
        session.base.emit(decoded(fixtureStream("device-session")[0]))
        let home = GrantRequest(
            serverID: "S1", serverName: "studio.local", folder: URL(fileURLWithPath: "/Users/me"),
            refusal: "/Users/me is the home folder: grant a project folder")
        session.ask(home)
        #expect(await eventually { model.grantRequest?.refusal != nil })
        await model.decideGrant(home, allow: true)
        #expect(session.decided.withLock { $0 } == [false])
        await model.decideGrant(home, allow: true)
        #expect(session.decided.withLock { $0 } == [false], "an ask answered is answered once")
    }

    @Test("a session that offers nothing asks nothing: no sheet")
    func none() async throws {
        let session = ScriptedSession()
        let model = SessionViewModel(starter: ScriptedStarter(sessions: [session]))
        model.start()
        session.emit(decoded(mockActorLines[0]))
        #expect(await eventually { model.transcript.status == .ready })
        #expect(model.grantRequest == nil)
    }
}
