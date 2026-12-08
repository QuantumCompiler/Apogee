import BusinessReads
import BusinessServer
import Foundation
import InfrastructureProcess
import PresentationServer
import Testing

/// The window over Activity's and Audit's documents (GUI 10e).
@MainActor
func activityWorld(activity: String = "serve-activity.json", audit: String = "audit-list.json") -> ScriptedRunner {
    let runner = scripted()
    runner.reading(ServerVerbs.activity, fixture(activity))
    runner.reading(ServerVerbs.audit(), fixture(audit))
    runner.reading(ServerVerbs.audit(AuditFilter(who: .device)), fixture("audit-list-devices.json"))
    return runner
}

/// The clock the recorded activity and audit are read by: the same day, a minute on.
let activityNow = ISO8601DateFormatter().date(from: "2026-12-08T09:54:00Z")!

@MainActor
func activityWindow(_ runner: ScriptedRunner, remembered: String, interval: Duration = .seconds(3600)) -> ServerWindowViewModel {
    let model = ServerWindowViewModel(runner: runner, remembered: remembered, interval: interval, now: { activityNow })
    model.locate = { LocalBinary(url: localBinary, versionLine: "apogee 0.2.4 (release)", identity: "a") }
    return model
}

@MainActor
@Suite("Activity (GUI 10e)")
struct ActivityTests {
    @Test("Activity shows each credential's row, connected first, metadata only, with the honesty line")
    func rows() async {
        let model = activityWindow(activityWorld(activity: "serve-activity-busy-handmade.json"), remembered: "activity")
        await model.opened()
        let activity = model.activity
        #expect(activity.fallback == nil)
        #expect(activity.honesty == ActivityViewModel.honestyLine)
        #expect(ActivityViewModel.honestyLine.contains("Anyone who controls this Mac can still read its disk"))
        #expect(activity.since.hasPrefix("Since the server started"))
        #expect(activity.rows.map(\.name) == ["Shortcuts", "Sam's iPhone", "Old iPad", "anonymous (others)"])
        #expect(activity.rows.map(\.kind) == ["App", "Device", "Device", "Unpaired"])
        let app = activity.rows[0]
        #expect(app.connected && app.state == "connected")
        #expect(app.running == ["a request queued on actor, place 2"])
        #expect(app.requests == "5 answered · 1 refused · 0 failed · 0 cancelled")
        #expect(app.use == ["actor: 5 requests, 3,010 tokens"])
        let phone = activity.rows[1]
        #expect(phone.running == ["a session on actor, 3 turns, running", "a request running on actor"], "an attached link is no request")
        #expect(phone.use == ["actor: 9 requests, about 2,152 tokens, estimated"], "an estimate said as one")
        #expect(activity.rows[2].state == "revoked")
        #expect(activity.rows[3].state.hasPrefix("last seen"))
    }

    @Test("The recorded activity: the admin token is This Mac, an unpaired caller its address")
    func recorded() async {
        let model = activityWindow(activityWorld(), remembered: "activity")
        await model.opened()
        #expect(Set(model.activity.rows.map(\.kind)) == ["This Mac", "Unpaired", "Device"])
        #expect(model.activity.rows.contains { $0.name == "127.0.0.1" })
        #expect(model.activity.connectedNow == ["127.0.0.1", "Sam's iPhone"], "the admin token's own read is not counted")
    }

    @Test("Nobody yet: its line, the honesty line still")
    func idle() async {
        let model = activityWindow(activityWorld(activity: "serve-activity-idle-handmade.json"), remembered: "activity")
        await model.opened()
        #expect(model.activity.rows.isEmpty)
        #expect(model.activity.empty == ActivityViewModel.emptyLine)
    }

    @Test("No server running: the CLI's refusal in its words")
    func noServer() async {
        let runner = activityWorld()
        runner.refusing(ServerVerbs.activity, exit: 1, stderr: fixture("serve-activity-none.err"))
        let model = activityWindow(runner, remembered: "activity")
        await model.opened()
        #expect(model.activity.fallback?.contains("no server is running for this install") == true)
    }

    @Test("A binary without serve activity: the fallback naming the release, and nothing run")
    func older() async {
        let runner = scripted(verbs: "reload\nservice\nstatus\n")
        let model = activityWindow(runner, remembered: "activity")
        await model.opened()
        #expect(model.activity.fallback == ActivityViewModel.olderLine)
        #expect(ActivityViewModel.olderLine.contains("apogee 0.2.4"))
        #expect(!runner.ran.contains(ServerVerbs.activity))

        let refusing = activityWorld()
        refusing.refusing(ServerVerbs.activity, exit: 109, stderr: "The following arguments were not expected: activity\n")
        refusing.answering(ServerVerbs.verbs(of: "serve"), .done(stdout: ""))
        let unanswered = activityWindow(refusing, remembered: "activity")
        await unanswered.opened()
        #expect(unanswered.activity.fallback == ActivityViewModel.olderLine)
    }

    @Test("Activity is read every two seconds while it is shown and the window visible, never while hidden or closed")
    func polls() async {
        let runner = activityWorld()
        let model = activityWindow(runner, remembered: "activity", interval: .milliseconds(20))
        await model.opened()
        let opened = runner.count(ServerVerbs.activity)
        #expect(opened >= 1)
        #expect(await eventually { runner.count(ServerVerbs.activity) > opened + 2 })
        model.visibility(false)
        try? await Task.sleep(for: .milliseconds(60))
        let hidden = runner.count(ServerVerbs.activity)
        try? await Task.sleep(for: .milliseconds(120))
        #expect(runner.count(ServerVerbs.activity) == hidden)
        model.visibility(true)
        #expect(await eventually { runner.count(ServerVerbs.activity) > hidden + 1 })
        model.closed()
        try? await Task.sleep(for: .milliseconds(60))
        let closed = runner.count(ServerVerbs.activity)
        try? await Task.sleep(for: .milliseconds(120))
        #expect(runner.count(ServerVerbs.activity) == closed)
        #expect(!runner.ran.contains(ServerVerbs.audit()), "only the place shown is read")
        #expect(ServerWindowViewModel.pollInterval == .seconds(2))
    }

    @Test("Stop, Restart and Remove name what is connected, once Activity has read it")
    func confirmsCount() async {
        let runner = activityWorld()
        let model = activityWindow(runner, remembered: "server")
        await model.opened()
        #expect(model.words(.stop).body.hasPrefix("Anything connected now is dropped."))
        await model.act(.stop)
        #expect(model.confirming == .stop)
        #expect(runner.ran.contains(ServerVerbs.activity), "asked, the count is read")
        #expect(model.words(.stop).body.hasPrefix("2 connected now are dropped: 127.0.0.1, Sam's iPhone."))
        #expect(model.words(.restart).body.hasPrefix("2 connected now are dropped"))
        #expect(!runner.ran.contains(ServerVerbs.stop))

        let idle = activityWorld(activity: "serve-activity-idle-handmade.json")
        let quiet = activityWindow(idle, remembered: "server")
        await quiet.opened()
        await quiet.act(.uninstall)
        #expect(quiet.words(.uninstall).body.hasPrefix("Nothing is connected now."))
    }
}

@MainActor
@Suite("Audit (GUI 10e)")
struct AuditTests {
    @Test("Audit lists newest first, who did what to what and how it ended, read-only")
    func rows() async {
        let model = activityWindow(activityWorld(), remembered: "audit")
        await model.opened()
        let audit = model.audit
        #expect(audit.fallback == nil)
        #expect(audit.rows.count == 15)
        #expect(audit.rows.first?.what == "POST /v1/admin/reload")
        #expect(audit.rows.first?.time.wholeMatch(of: /\d\d:\d\d/) != nil, "today's entry by its time, in this Mac's zone")
        #expect(audit.rows.contains { $0.who == "You, at this Mac" && $0.what == "config set · serve.session_ttl" && $0.outcome == "done" })
        #expect(audit.rows.contains { $0.who == "Device Sam's iPhone" && $0.what == "POST /v1/chat/completions" })
        let refused = audit.rows.first { $0.refused }
        #expect(refused?.outcome == "refused: authentication_error")
        #expect(refused?.who == "127.0.0.1", "an unadmitted caller by its peer")
        #expect(audit.keeps == "Kept 90 days: who, what and when, never what was asked. Read-only; nothing here clears it.")
    }

    @Test("Filtered by who and by kind, each the CLI's own flag, a reply for an older filter dropped")
    func filters() async {
        let runner = activityWorld()
        runner.reading(ServerVerbs.audit(AuditFilter(who: .device, kind: .inference)), fixture("audit-list-devices.json"))
        let model = activityWindow(runner, remembered: "audit")
        await model.opened()
        await model.audit.choose(who: .device)
        #expect(runner.ran.last == ["audit", "list", "--actor", "device"])
        #expect(model.audit.rows.count == 2 && model.audit.rows.allSatisfy { $0.who.hasPrefix("Device") })
        await model.audit.choose(kind: .inference)
        #expect(runner.ran.last == ["audit", "list", "--actor", "device", "--door", "inference"])
        #expect(model.audit.filter == AuditFilter(who: .device, kind: .inference))
        #expect(AuditViewModel.whoWords.map(\.1) == ["Everyone", "This Mac", "Devices", "Apps"])
        #expect(AuditViewModel.kindWords.map(\.0) == AuditKind.allCases)

        // A reply that lands after the filter moved on is dropped.
        let apps = ServerVerbs.audit(AuditFilter(who: .app))
        runner.reading(apps, fixture("audit-list-devices.json"))
        runner.hold(apps)
        await model.audit.choose(kind: .everything)
        let pending = Task { await model.audit.choose(who: .app) }
        #expect(await eventually { runner.ran.contains(apps) })
        await model.audit.choose(who: .everyone)
        #expect(model.audit.rows.count == 15)
        runner.release(apps)
        await pending.value
        #expect(model.audit.filter == AuditFilter())
        #expect(model.audit.rows.count == 15, "the devices' reply came for a filter no longer chosen")
    }

    @Test("Nothing matches: its line; a binary without audit: the fallback naming the release")
    func emptyAndOlder() async {
        let runner = activityWorld()
        runner.reading(ServerVerbs.audit(), #"{"object":"audit","entries":[],"keep_days":90,"oldest":null,"newest":null,"skipped":0,"truncated":false}"#)
        let model = activityWindow(runner, remembered: "audit")
        await model.opened()
        #expect(model.audit.empty == AuditViewModel.emptyLine)

        let older = activityWorld()
        older.refusing(ServerVerbs.audit(), exit: 109, stderr: "The following arguments were not expected: audit list\n")
        let old = activityWindow(older, remembered: "audit")
        await old.opened()
        #expect(old.audit.fallback == AuditViewModel.olderLine)
        #expect(AuditViewModel.olderLine.contains("apogee 0.2.4"))
    }

    @Test("Activity's and Audit's reads run this Mac's binary alone, its argv a person's")
    func localOnly() async {
        let runner = activityWorld()
        let model = activityWindow(runner, remembered: "activity")
        await model.opened()
        model.go(.audit)
        #expect(await eventually { runner.ran.contains(ServerVerbs.audit()) })
        #expect(runner.binaries.allSatisfy { $0 == localBinary })
        #expect(runner.ran.allSatisfy { $0.first.map { ["serve", "config", "devices", "apps", "audit", "people", "usage", "__complete"].contains($0) } ?? false })
    }

    @Test("Its keys: ⌘4 Activity, ⌘5 Audit; a remembered place opens it")
    func keys() {
        #expect(ServerKeyMap.places.map(\.symbols) == ["⌘1", "⌘2", "⌘3", "⌘4", "⌘5", "⌘6"])
        #expect(ServerKeyMap.places.map(\.label) == ["Server", "Devices", "Apps", "Activity", "Audit", "People"])
        #expect(ServerPlace.remembered("activity") == .activity)
        #expect(ServerPlace.remembered("audit") == .audit)
        #expect(ServerPlace.remembered("people") == .people)
        #expect(ServerPlace.remembered("settings") == .server, "a place not built opens Server")
    }
}
