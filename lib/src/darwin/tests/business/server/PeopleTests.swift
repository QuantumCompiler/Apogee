import BusinessReads
import DataProtocol
import Foundation
import InfrastructureProcess
import Testing

@testable import BusinessServer

/// People's documents and lines (GUI 10c), read as the binary prints them --
/// recorded by `scripts/refresh-server-fixtures.sh` against the build tree's
/// binary; the standing answers by hand, as recording one needs a member's chat.
@Suite("People's documents and lines")
struct PeopleTests {
    @Test("people list: the owner first, every member's preset, access, devices, apps, grant, limit and what is kept")
    func list() throws {
        let people = People(document: document("people-list.json"))
        #expect(people.people.map(\.name) == ["Owner", "bob", "carol", "dave", "erin"])
        let owner = try #require(people.owner)
        #expect(owner.isOwner && owner.preset == nil && owner.access == nil, "the owner has every right, listed as no access")
        #expect(owner.devices == ["Sam's iPhone", "iPad"] && owner.apps == ["Shortcuts", "Notes"])
        #expect(people.members.map(\.name) == ["bob", "carol", "dave", "erin"])
        let bob = try #require(people.person("bob"))
        #expect(bob.preset == "family" && bob.edited && bob.keeps)
        #expect(bob.access?.tools == ["outbound"] && bob.access?.backends == ["actor"] && bob.access?.tasks == ["goal"])
        #expect(bob.devices == ["Bob's phone"] && bob.apps == ["Bob's Shortcuts"])
        #expect(bob.cloud == ["household"] && bob.hasGrant)
        #expect(bob.limit?.text == "tokens:1000/month" && bob.limit?.amount == 1000 && bob.limit?.unit == "tokens")
        #expect(bob.kept?.notes == 0 && bob.addedAt != nil && bob.personID?.hasPrefix("p_") == true)
        let carol = try #require(people.person("carol"))
        #expect(carol.preset == "limited" && !carol.keeps, "a guest keeps nothing")
        #expect(!carol.drifted, "an empty preset_adds is no drift")
        #expect(people.person("dave")?.access?.tools == ["read"])
        #expect(people.person("erin")?.hasGrant == false)
    }

    @Test("the owner alone: no members")
    func ownerAlone() {
        let people = People(document: document("people-list-owner.json"))
        #expect(people.members.isEmpty && people.owner != nil)
    }

    @Test("a field the binary adds is kept and ignored; one it drops reads as unknown, never wrong")
    func additive() throws {
        let text = #"{"object":"list","data":[{"object":"person","id":"p_1","name":"amy","owner":false,"preset":"full","edited":false,"access":{"tools":["read"]},"keeps":true,"devices":[],"apps":[],"future":{"x":1}}]}"#
        let amy = try #require(People(document: ReadDocument(text: text)!).person("amy"))
        #expect(amy.cloud == nil, "no cloud field before the CLI's 63c: unknown, not empty")
        #expect(amy.limit == nil && amy.kept == nil && amy.presetAdds == nil && !amy.drifted)
        #expect(amy.access?.tools == ["read"])
    }

    @Test("a dry run: the person as it would be, the CLI's words, the disk sentence, and whether anything changes")
    func previews() {
        let add = PersonPreview(document: document("people-add-family-dry-run.json"))
        #expect(add.dryRun && add.person.name == "bob" && add.person.personID == nil)
        #expect(add.words.hasPrefix("bob may use backend 'actor'"))
        #expect(add.disk?.contains("whoever controls this Mac can still read its disk") == true)
        let access = PersonPreview(document: document("people-access-dry-run.json"))
        #expect(access.dryRun && access.changed == true && access.person.access?.tools == ["read", "edit"])
        #expect(PersonPreview.words(added: fixture("people-add-family.json"))?.hasPrefix("bob may use") == true)
        #expect(PersonPreview.words(added: "not json") == nil)
    }

    @Test("usage: each person's totals, the limit and what is left, and backend by backend what is billed")
    func usage() throws {
        let all = UsageReport(document: document("usage-all.json"))
        #expect(all.people.map(\.name) == ["Owner", "bob", "carol", "dave", "erin"])
        #expect(all.period == "month" && all.currency == "USD" && !all.start.isEmpty && !all.end.isEmpty)
        let bob = try #require(UsageReport(document: document("usage-bob.json")).person("bob"))
        #expect(bob.limitText == "tokens:1000/month" && bob.limitUsed == 800 && bob.remaining == 200 && bob.over == 0)
        #expect(bob.resetsOn == "2027-01-01")
        #expect(bob.byBackend.map(\.backend) == ["actor", "household"])
        #expect(bob.billedTokens == 800, "only the metered backend's tokens are billed")
        #expect(UsageReport(document: document("usage-bob.json")).meteredBackends == ["household"])
        let atLimit = try #require(UsageReport(document: document("usage-bob-at-limit.json")).person("bob"))
        #expect((atLimit.remaining ?? 1) <= 0)
        #expect(all.person("carol")?.limitText == nil && all.person("carol")?.remaining == nil)
    }

    @Test("auth list: each stored key by provider and date, never a key; the backends that bill one")
    func keys() {
        let keys = StoredKeys(document: document("auth-list.json"))
        #expect(keys.keys.map(\.provider) == ["openai"] && keys.keys.first?.storedAt.isEmpty == false)
        #expect(keys.backends.map(\.name) == ["cloud"] && keys.backends.first?.source == "store")
        #expect(!fixture("auth-list.json").contains("not-a-real-key"), "the recorded key never reaches the document")
    }

    @Test("standing answers: tool names and a count of websites; the everyone-allowed tools")
    func grants() {
        #expect(PersonGrants(document: document("people-grants.json")).isEmpty)
        let handmade = PersonGrants(document: document("people-grants-handmade.json"))
        #expect(handmade.tools == ["edit_file", "web_fetch"] && handmade.websites == 3)
        #expect(ToolPermissions(document: document("config-get-permissions.json")).allowed.contains("edit_file"))
    }

    @Test("apps list: what an app holds beyond its person's access")
    func beyond() throws {
        let apps = PairedApps(document: document("apps-list-beyond.json"))
        let bobs = try #require(apps.apps.first { $0.name == "Bob's Shortcuts" })
        #expect(bobs.beyond.tools == ["read"])
        #expect(apps.apps.first?.beyond.isEmpty == true)
    }

    @Test("every line: names after --, options before; the reads' arguments as typed")
    func lines() {
        #expect(PeopleVerbs.list == ["people", "list"])
        #expect(PeopleVerbs.usage("-x", period: .week) == ["usage", "--person", "-x", "--period", "week", "--by", "backend"])
        #expect(PeopleVerbs.personGrants("-x") == ["people", "grants", "--", "-x"])
        #expect(PeopleVerbs.forgetGrants("bob") == ["people", "grants", "--forget-all", "--", "bob"])
        #expect(PeopleVerbs.add("bob", preset: "family", dryRun: true) == ["people", "add", "--preset", "family", "--dry-run", "--", "bob"])
        #expect(PeopleVerbs.add("bob", preset: nil, dryRun: false) == ["people", "add", "--output-format", "json", "--", "bob"])
        #expect(
            PeopleVerbs.add("bob", preset: nil, allow: ["tools:edit"], dryRun: true)
                == ["people", "add", "--allow", "tools:edit", "--dry-run", "--", "bob"],
            "--allow eats a -- directly after it, so another option follows it")
        #expect(
            PeopleVerbs.access("dave", AccessChange(allow: ["tools:edit"], deny: ["tools:read"]), dryRun: false)
                == ["people", "access", "--allow", "tools:edit", "--deny", "tools:read", "--output-format", "text", "--", "dave"])
        #expect(
            PeopleVerbs.access("bob", AccessChange(cloud: ["household"], limit: "tokens:1000/month"), dryRun: true)
                == ["people", "access", "--cloud", "household", "--limit", "tokens:1000/month", "--dry-run", "--", "bob"])
        #expect(PeopleVerbs.access("bob", AccessChange(noCloud: true), dryRun: false).contains("--no-cloud"))
        #expect(PeopleVerbs.rename("owner", to: "Sam") == ["people", "rename", "--", "owner", "Sam"])
        #expect(PeopleVerbs.remove("-h") == ["people", "remove", "--yes", "--", "-h"])
        #expect(PeopleVerbs.addKey("openai") == ["auth", "add", "--stdin", "--", "openai"])
        #expect(PeopleVerbs.pair(for: "-x") == ["devices", "pair", "--for", "-x"])
        #expect(PeopleVerbs.taskLimit(.perMember) == ["config", "get", "tasks.per_member"])
        #expect(PeopleVerbs.setTaskLimit(.memberSlots, to: "2") == ["config", "set", "--", "tasks.member_slots", "2"])
        #expect(AccessChange().isEmpty && !AccessChange(deny: ["tools:read"]).isEmpty)
        #expect(AccessChange(deny: ["tools:read"]).narrows && AccessChange(noCloud: true).narrows && !AccessChange(allow: ["tools:read"]).narrows)
    }

    @Test("an apogee before people: older, never a failure")
    func older() async {
        let runner = ScriptedRunner()
        runner.refusing(PeopleVerbs.list, exit: 109, stderr: fixture("people-older.err"))
        let reader = ServerReader(runner: runner, binary: localBinary)
        #expect(await reader.people() == .older)
        runner.refusing(PeopleVerbs.list, exit: 1, stderr: "apogee people: people.json is not one this apogee reads")
        guard case .failed(let words) = await reader.people() else {
            Issue.record("a failure is a failure")
            return
        }
        #expect(words.contains("people.json"))
    }

    @Test("a task limit: config get's text, or nothing when the binary has no such key")
    func taskLimits() async {
        let runner = ScriptedRunner()
        runner.answering(PeopleVerbs.taskLimit(.queuePerMember), .done(stdout: fixture("config-get-tasks-queue_per_member.txt")))
        runner.answering(PeopleVerbs.taskLimit(.ownerSlots), .failed(exit: ChildExit(reason: .exited, status: 1), stderrTail: BoundedTail()))
        let reader = ServerReader(runner: runner, binary: localBinary)
        #expect(await reader.taskLimit(.queuePerMember) == "10")
        #expect(await reader.taskLimit(.ownerSlots) == nil)
        #expect(await reader.taskLimit(.perMember) == nil, "empty output is no value")
    }
}
