import BusinessSession
import DataProtocol
import Foundation
import PresentationSession
import Testing

/// `line` carrying the `seq` a served session's log gave it.
private func withSeq(_ line: String, _ seq: Int, turn: Int = 1) -> SessionEvent {
    var fields = JSONValue.parse(line)!.objectValue!
    fields["seq"] = .number(Double(seq))
    fields["turn"] = .number(Double(turn))
    return decoded(JSONValue.object(fields).serialized)
}

/// A served session's card answered on another of the person's devices
/// (the CLI's 59b `net_answered`): it closes here, said once (GUI 7c).
@Suite("A card answered on another device (GUI 7c)")
struct AnsweredElsewhereTests {
    static let permission = mockActorLines.first { $0.contains(#""kind":"permission""#) }!

    func asked() -> Transcript {
        var transcript = Transcript()
        transcript.apply(decoded(fixtureStream("device-session")[0]))
        _ = transcript.userSent("Change my notes.")
        transcript.apply(withSeq(Self.permission, 57))
        return transcript
    }

    @Test("net_answered closes the card whose question had that seq, unanswered here, and says where")
    func closes() throws {
        var transcript = asked()
        let card = try #require(transcript.standingCard)
        #expect(transcript.status == .waiting(turn: 1))
        transcript.apply(decoded(#"{"type":"net_answered","question_seq":57,"device":"laptop","person":"Taylor","seq":58}"#))
        #expect(transcript.standingCard == nil)
        guard case .permission(let closed) = transcript.items.first(where: { $0.id == card })?.content else {
            Issue.record("no card")
            return
        }
        #expect(closed.closed && closed.answer == nil && closed.seq == 57)
        guard case .notice(let said) = transcript.items.last?.content else {
            Issue.record("nothing said")
            return
        }
        #expect(said == "Answered on laptop, by Taylor.")
        #expect(transcript.status == .working(turn: 1))
        #expect(!transcript.items.contains { if case .unknown = $0.content { true } else { false } }, "never an unknown row")
    }

    @Test("another question's seq, or a card answered here, draws nothing")
    func leavesOthers() throws {
        var transcript = asked()
        let before = transcript.items.count
        transcript.apply(decoded(#"{"type":"net_answered","question_seq":12,"device":"laptop","seq":58}"#))
        #expect(transcript.standingCard != nil)
        #expect(transcript.items.count == before)

        let took = transcript.answered(try #require(transcript.standingCard), with: ["yes"])
        #expect(took)
        transcript.apply(decoded(#"{"type":"net_answered","question_seq":57,"device":"this-mac","seq":59}"#))
        #expect(transcript.items.count == before, "this device's own answer is not said again")
    }

    @Test("the line names what the server named")
    func words() {
        #expect(Transcript.answeredOn(device: "laptop", person: nil) == "Answered on laptop.")
        #expect(Transcript.answeredOn(device: nil, person: nil) == "Answered on another device.")
    }
}
