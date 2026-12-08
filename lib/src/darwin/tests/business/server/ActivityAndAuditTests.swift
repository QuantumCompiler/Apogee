import BusinessReads
import DataProtocol
import Foundation
import InfrastructureProcess
import Testing

@testable import BusinessServer

/// Activity's and Audit's documents (GUI 10e): `serve activity` (the CLI's
/// 62e) and `audit list` (62f), recorded from the build-tree binary by
/// `scripts/refresh-server-fixtures.sh`, the busy and idle activity by hand.
@Suite("Activity's and Audit's documents")
struct ActivityAndAuditTests {
    @Test("serve activity as recorded: a row per credential, typed, every field kept")
    func activityRecorded() throws {
        let activity = ServeActivity(document: document("serve-activity.json"))
        #expect(activity.since == "2026-12-08T09:53:01Z" && activity.windowSeconds == 300)
        #expect(activity.rows.map(\.key) == ["admin", "anonymous:127.0.0.1", "device:Sam's iPhone"])
        let phone = try #require(activity.rows.first { $0.kind == "device" })
        #expect(phone.name == "Sam's iPhone" && phone.connected && !phone.revoked)
        #expect(phone.requests == ActivityRow.Requests(ok: 2, refused: 0, failed: 0, cancelled: 0))
        let actor = try #require(phone.backends.first)
        #expect(actor.name == "actor" && actor.requests == 2)
        #expect(actor.promptTokens == 0 && actor.completionTokens == 0)
        #expect(actor.estimatedPromptTokens == 4 && actor.estimatedCompletionTokens == 2, "the estimate apart, never mixed in")
        let anonymous = try #require(activity.rows.first { $0.kind == "anonymous" })
        #expect(anonymous.name == nil && anonymous.label == "127.0.0.1", "an unpaired caller is named by its address")
        #expect(anonymous.requests.refused == 1)
        #expect(activity.document.value["rows"]?.arrayValue?.first?["tools"] != nil, "unknown fields kept")
    }

    @Test("serve activity, busy: in flight with its state and place, live sessions, a revoked row, the folded anonymous")
    func activityBusy() throws {
        let activity = ServeActivity(document: document("serve-activity-busy-handmade.json"))
        let app = try #require(activity.rows.first { $0.key == "app:Shortcuts" })
        #expect(app.inFlight == [ActivityRow.Call(method: "POST", route: "/v1/chat/completions", backend: "actor", state: "queued", place: 2, started: "2026-12-08T09:27:58Z")])
        let phone = try #require(activity.rows.first { $0.key == "device:Sam's iPhone" })
        #expect(phone.inFlight.map(\.state) == ["running", "attached"])
        #expect(phone.sessions == [ActivityRow.Session(backend: "actor", turns: 3, state: "running")])
        #expect(phone.tools == ["read_file": 3])
        #expect(activity.rows.first { $0.key == "device:Old iPad" }?.revoked == true)
        let others = try #require(activity.rows.first { $0.key == "anonymous (others)" })
        #expect(others.folded == 2 && others.label == "anonymous (others)")
    }

    @Test("several servers on one install: their documents, a list, read as one")
    func activitySeveral() async throws {
        let one = fixture("serve-activity.json")
        let two = fixture("serve-activity-busy-handmade.json")
        let runner = ScriptedRunner()
        runner.outcome(ServerVerbs.activity, .undecodable(stdout: "[\(one),\(two)]", stderrTail: BoundedTail()))
        let read = await ServerReader(runner: runner, binary: localBinary).activity()
        let activity = try #require(read.value)
        #expect(activity.rows.count == 7)
        #expect(activity.since == "2026-12-08T08:55:34Z", "the earliest start")
    }

    @Test("serve activity with no server running: a failure in the CLI's words, never older")
    func activityNoServer() async {
        let runner = ScriptedRunner()
        runner.refusing(ServerVerbs.activity, exit: 1, stderr: fixture("serve-activity-none.err"))
        let read = await ServerReader(runner: runner, binary: localBinary).activity()
        guard case .failed(let words) = read else {
            Issue.record("read as \(read)")
            return
        }
        #expect(words.contains("no server is running for this install"))
    }

    @Test("a binary before serve activity or audit: older, by its refusal")
    func older() async {
        let runner = ScriptedRunner()
        runner.refusing(ServerVerbs.activity, exit: 109, stderr: "The following arguments were not expected: activity\nRun with --help for more information.")
        runner.refusing(ServerVerbs.audit(), exit: 109, stderr: "The following arguments were not expected: audit list\nRun with --help for more information.")
        let reader = ServerReader(runner: runner, binary: localBinary)
        #expect(await reader.activity() == .older)
        #expect(await reader.audit(AuditFilter()) == .older)
    }

    @Test("audit list as recorded: newest first, each entry's actor, door, action, targets and outcome; the keep")
    func auditRecorded() throws {
        let log = AuditLog(document: document("audit-list.json"))
        #expect(log.keepDays == 90 && log.oldest == "2026-12-08" && log.newest == "2026-12-08")
        #expect(log.skipped == 0 && !log.truncated)
        #expect(log.entries.count == 15)
        #expect(log.entries.map(\.time) == log.entries.map(\.time).sorted(by: >), "newest first, as the CLI lists it")
        let refused = try #require(log.entries.first { $0.outcome == "refused" })
        #expect(refused.actor.kind == "unknown" && refused.actor.peer == "127.0.0.1")
        #expect(refused.status == 401 && refused.reason == "authentication_error" && refused.door == "admin")
        let set = try #require(log.entries.first { $0.action == "config set" })
        #expect(set.actor.kind == "local" && set.actor.via == "pipe" && set.actor.user == "someone")
        #expect(set.target == ["serve.session_ttl"] && set.door == "cli")
        #expect(log.entries.compactMap(\.actor.user).allSatisfy { $0 == "someone" }, "the recording Mac's account is never kept")
        let served = try #require(log.entries.first { $0.door == "inference" })
        #expect(served.actor.kind == "device" && served.actor.name == "Sam's iPhone" && served.actor.personName == "Owner")
        let pair = try #require(log.entries.first { $0.detail["registry"] == "paired" })
        #expect(pair.action.hasPrefix("devices pair") || pair.action.hasPrefix("apps pair"))
    }

    @Test("audit's filters are the CLI's own flags, before nothing a person typed")
    func auditFilters() {
        #expect(ServerVerbs.audit() == ["audit", "list"])
        #expect(ServerVerbs.audit(AuditFilter(who: .device)) == ["audit", "list", "--actor", "device"])
        #expect(ServerVerbs.audit(AuditFilter(who: .local, kind: .admin)) == ["audit", "list", "--actor", "local", "--door", "admin"])
        #expect(ServerVerbs.audit(AuditFilter(kind: .inference)) == ["audit", "list", "--door", "inference"])
        #expect(AuditWho.allCases.map(\.actor) == [nil, "local", "device", "app"])
        #expect(AuditKind.allCases.map(\.door) == [nil, "cli", "admin", "inference", "harness", "command"])
    }

    @Test("an audit read with a filter: the devices' alone, as the binary filtered them")
    func auditFiltered() async throws {
        let runner = ScriptedRunner()
        runner.reading(ServerVerbs.audit(AuditFilter(who: .device)), fixture("audit-list-devices.json"))
        let log = try #require(await ServerReader(runner: runner, binary: localBinary).audit(AuditFilter(who: .device)).value)
        #expect(log.entries.count == 2 && log.entries.allSatisfy { $0.actor.kind == "device" })
        #expect(runner.ran == [["audit", "list", "--actor", "device"]])
    }

    @Test("metadata only: no recorded activity or audit document holds a token, a code or a prompt")
    func metadataOnly() {
        for name in ["serve-activity.json", "serve-activity-busy-handmade.json", "audit-list.json", "audit-list-devices.json"] {
            let text = fixture(name)
            #expect(!text.isEmpty, "\(name)")
            for shape in ["apd_", "apa_", "\"hello\"", "\"content\"", "\"messages\"", "\"secret\"", "\"code\""] {
                #expect(!text.contains(shape), "\(name) holds \(shape)")
            }
        }
    }
}
