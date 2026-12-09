import BusinessReads
import BusinessServer
import Foundation
import InfrastructureProcess
@testable import PresentationServer
import Testing

/// People's world (GUI 10c): the household the fixture script records -- the
/// owner, bob (Family, edited, the household key with a limit), carol
/// (Limited), dave (Family, edited) and erin -- read as the binary prints it.
@MainActor
func scriptedPeople(list: String = fixture("people-list.json"), peopleVerbs: String = fixture("complete-people.txt")) -> ScriptedRunner {
    let runner = scriptedDevices(devices: "devices-list-people.json", apps: "apps-list-beyond.json")
    runner.reading(ServerVerbs.activity, fixture("serve-activity.json"))
    runner.reading(PeopleVerbs.list, list)
    runner.reading(PeopleVerbs.usage, fixture("usage-all.json"))
    runner.reading(PeopleVerbs.usage("bob", period: .month), fixture("usage-bob.json"))
    runner.reading(PeopleVerbs.keys, fixture("auth-list.json"))
    runner.reading(PeopleVerbs.personGrants("bob"), fixture("people-grants-handmade.json"))
    runner.reading(PeopleVerbs.personGrants("carol"), fixture("people-grants.json"))
    runner.reading(PeopleVerbs.permissions, fixture("config-get-permissions.json"))
    runner.reading(PeopleVerbs.add("bob", preset: "family", dryRun: true), fixture("people-add-family-dry-run.json"))
    runner.reading(PeopleVerbs.access("dave", AccessChange(allow: ["tools:edit"]), dryRun: true), fixture("people-access-dry-run.json"))
    runner.refusing(
        PeopleVerbs.access("bob", AccessChange(allow: ["backend:household"]), dryRun: true), exit: 1,
        stderr: fixture("people-access-refused-metered.err"))
    for key in TaskLimitKey.allCases {
        runner.answering(PeopleVerbs.taskLimit(key), .done(stdout: fixture("config-get-tasks-\(key.rawValue).txt")))
    }
    runner.answering(ServerVerbs.verbs(of: "people"), .done(stdout: peopleVerbs))
    return runner
}

/// The recorded people's clock: the same day, minutes on.
let peopleNow = ISO8601DateFormatter().date(from: "2026-12-08T12:05:00Z")!

@MainActor
func peopleWindow(_ runner: ScriptedRunner) async -> ServerWindowViewModel {
    await opened(runner, at: .people, now: peopleNow)
}

/// The verbs People may run: what it reads and what it changes -- never a
/// read of what a member said (`chats`, `knowledge`, `task status`, `task list`).
func peopleMayRun(_ argv: [String]) -> Bool {
    let allowed: [[String]] = [
        ["people"], ["usage"], ["auth", "list"], ["auth", "add"], ["devices"], ["apps"], ["serve"], ["config", "get", "permissions"],
        ["config", "get", "serve"], ["config", "get", "tasks."], ["config", "set", "--", "tasks."], ["__complete"],
    ]
    let line = argv.joined(separator: " ")
    return allowed.contains { line.hasPrefix($0.joined(separator: " ")) }
}

@MainActor
@Suite("People's list (GUI 10c)", .timeLimit(.minutes(1)))
struct PeopleListTests {
    @Test("The owner first, then each member: preset, devices and apps, this period's use against the limit, billed said")
    func rows() async {
        let model = await peopleWindow(scriptedPeople())
        let people = model.people
        #expect(people.fallback == nil)
        #expect(people.rows.map(\.name) == ["Owner", "bob", "carol", "dave", "erin"])
        #expect(people.rows[0].standing == "Owner · this Mac’s account" && people.rows[0].isOwner)
        let bob = people.rows[1]
        #expect(bob.standing == "Member · Family, edited")
        #expect(bob.devices == "1 device: Bob's phone · 1 app: Bob's Shortcuts")
        #expect(bob.use == "3 requests this period · 800 of 1,000 tokens a month, 200 tokens left, billed")
        #expect(bob.billed)
        #expect(people.rows[2].standing == "Member · Limited" && !people.rows[2].billed)
        #expect(people.rows[2].devices == "no devices · no apps")
        #expect(people.empty.isEmpty)
        #expect(people.honesty == ActivityViewModel.honestyLine)
        #expect(people.canAdd && people.canRemove && people.canRename)
    }

    @Test("The owner alone: the empty line, Add still offered")
    func ownerAlone() async {
        let model = await peopleWindow(scriptedPeople(list: fixture("people-list-owner.json")))
        #expect(model.people.rows.map(\.name) == ["Owner"])
        #expect(model.people.empty == PeopleViewModel.emptyLine)
        #expect(model.people.canAdd)
    }

    @Test("An apogee before people: one line naming the release, nothing else run for the place")
    func older() async {
        let runner = scriptedPeople()
        runner.refusing(PeopleVerbs.list, exit: 109, stderr: fixture("people-older.err"))
        let model = await peopleWindow(runner)
        #expect(model.people.fallback == PeopleViewModel.olderLine)
        #expect(PeopleViewModel.olderLine.contains("apogee 0.2.4"))
        #expect(model.people.rows.isEmpty)
        #expect(!runner.ran.contains(PeopleVerbs.usage), "no usage read once people is older")
    }

    @Test("A failed read: the CLI's words, no rows")
    func failed() async {
        let runner = scriptedPeople()
        runner.refusing(PeopleVerbs.list, exit: 1, stderr: "apogee people: people.json is not one this apogee reads")
        let model = await peopleWindow(runner)
        #expect(model.people.fallback?.contains("people.json is not one this apogee reads") == true)
        #expect(model.people.rows.isEmpty)
    }

    @Test("⌘6 People, remembered")
    func place() {
        #expect(ServerPlace.people.title == "People")
        #expect(ServerPlace.remembered("people") == .people)
    }
}

@MainActor
@Suite("A member's page (GUI 10c)", .timeLimit(.minutes(1)))
struct MemberPageTests {
    @Test("bob's page: access part by part, standing answers, devices, apps beyond struck, keys, grant, use, data, tasks")
    func page() async {
        let model = await peopleWindow(scriptedPeople())
        let people = model.people
        await people.open("bob")
        #expect(people.member?.name == "bob")
        #expect(people.subtitle == "Member · Family, edited · their access, never their contents")
        #expect(people.accessParts.first { $0.part == .tools }?.items == "outbound")
        #expect(people.accessParts.first { $0.part == .collections }?.items == "none")
        #expect(people.grantLines.map(\.text) == [
            "edit_file -- allowed for everyone by this server’s Permissions", "web_fetch: answered always", "3 websites: their names are theirs",
        ])
        #expect(people.canForgetGrants)
        #expect(people.deviceLines.count == 1 && people.deviceLines[0].text.hasPrefix("Bob's phone · "))
        #expect(people.appLines.map(\.tone) == [.plain, .beyond])
        #expect(people.appLines.last?.text == "beyond bob’s access: \(AppScope(tools: ["read"]).words)")
        #expect(people.keyLines.count == 1 && people.keyLines[0].text.hasPrefix("openai · stored "))
        #expect(people.grantLine.text == "Granted for household · up to tokens:1000/month · billed on the household key")
        #expect(people.grantLine.tone == .billed)
        let usage = people.usageLines
        #expect(usage.map(\.text).contains("household: 2 requests, \(ActivityViewModel.tokens(800)) · billed"))
        #expect(usage.last?.text == "Limit: 800 of 1,000 tokens a month, 200 tokens left · resets 2027-01-01")
        #expect(people.dataLines.first?.text == "0 notes · 0 collections of their own")
        #expect(people.dataLines.last?.text == PeopleViewModel.countsLine)
        #expect(people.taskLines.map(\.value) == ["1", "1", "1", "10"])
        #expect(!people.tasksNote.isEmpty && people.tasksNote != PeopleViewModel.olderTasksLine)
    }

    @Test("A guest keeps nothing; no grant is said not granted; no standing answer is said asked each time")
    func guest() async {
        let model = await peopleWindow(scriptedPeople())
        await model.people.open("carol")
        #expect(model.people.dataLines == [PageLine(PeopleViewModel.guestLine)])
        #expect(model.people.grantLine.text == "Not granted: carol uses this server’s local models only.")
        #expect(model.people.grantLines.map(\.text) == ["No standing answers: they are asked each time."])
        #expect(!model.people.canForgetGrants)
    }

    @Test("At the limit: the limit line warns")
    func atLimit() async {
        let runner = scriptedPeople()
        runner.reading(PeopleVerbs.usage("bob", period: .month), fixture("usage-bob-at-limit.json"))
        let model = await peopleWindow(runner)
        await model.people.open("bob")
        #expect(model.people.usageLines.last?.tone == .warning)
    }

    @Test("Another period: usage read again for it; the owner has no page")
    func period() async {
        let runner = scriptedPeople()
        runner.reading(PeopleVerbs.usage("bob", period: .week), fixture("usage-bob.json"))
        let model = await peopleWindow(runner)
        await model.people.open("Owner")
        #expect(model.people.chosen == nil)
        await model.people.open("bob")
        await model.people.choose(period: .week)
        #expect(runner.ran.contains(PeopleVerbs.usage("bob", period: .week)))
        #expect(model.people.period == .week && !model.people.usageLines.isEmpty)
        model.people.close()
        #expect(model.people.member == nil)
    }

    @Test("An apogee without grants and task limits: each part's line names the release")
    func olderParts() async {
        let runner = scriptedPeople(peopleVerbs: "add\nlist\nrename\nremove\naccess\n")
        for key in TaskLimitKey.allCases {
            runner.answering(PeopleVerbs.taskLimit(key), .failed(exit: ChildExit(reason: .exited, status: 1), stderrTail: BoundedTail()))
        }
        let model = await peopleWindow(runner)
        await model.people.open("bob")
        #expect(model.people.grantLines.map(\.text) == [PeopleViewModel.olderGrantsLine])
        #expect(model.people.tasksNote == PeopleViewModel.olderTasksLine)
        #expect(!runner.ran.contains(PeopleVerbs.personGrants("bob")), "grants not asked of a binary without them")
    }
}

@MainActor
@Suite("People's changes (GUI 10c)", .timeLimit(.minutes(1)))
struct PeopleChangesTests {
    @Test("Add: previewed by the dry run -- its words and the disk sentence -- then written, read back, and the page opened")
    func add() async throws {
        let runner = scriptedPeople()
        runner.answering(PeopleVerbs.add("bob", preset: "family", dryRun: false), .done(stdout: fixture("people-add-family.json")))
        let model = await peopleWindow(runner)
        model.people.add()
        let sheet = try #require(model.addPerson)
        #expect(model.sheet == .addPerson)
        #expect(!sheet.canAdd, "nothing is added before the CLI says what it would")
        sheet.name = "bob"
        await sheet.previewAdd()
        #expect(sheet.preview?.words.hasPrefix("bob may use backend 'actor'") == true)
        #expect(sheet.preview?.disk?.contains("whoever controls this Mac") == true)
        #expect(sheet.canAdd)
        sheet.preset = "limited"
        #expect(!sheet.canAdd, "a preview for another preset does not stand")
        sheet.preset = "family"
        let before = runner.ran.count
        await sheet.add()
        #expect(runner.ran[before...].contains(PeopleVerbs.add("bob", preset: "family", dryRun: false)))
        #expect(model.said.hasPrefix("bob may use"))
        #expect(model.addPerson == nil && model.sheet == nil)
        #expect(model.people.chosen == "bob")
    }

    @Test("Access: a toggle is a --deny or --allow, previewed, and narrowing says what it closes now")
    func access() async throws {
        let runner = scriptedPeople()
        let model = await peopleWindow(runner)
        await model.people.editAccess("dave")
        let editor = try #require(model.accessEditor)
        #expect(model.sheet == .access(person: "dave"))
        let tools = try #require(editor.rows.first { $0.part == .tools })
        #expect(tools.items.map(\.entry) == ["read", "outbound", "edit", "write", "shell"])
        #expect(tools.items.map(\.on) == [true, false, false, false, false])
        editor.toggle(.tools, "edit")
        #expect(editor.change == AccessChange(allow: ["tools:edit"]))
        #expect(editor.appliesWords == "It applies to what dave starts next.")
        #expect(!editor.canApply)
        await editor.previewChange()
        #expect(editor.preview?.changed == true && editor.canApply)
        editor.toggle(.tools, "read")
        #expect(editor.change.deny == ["tools:read"] && editor.appliesWords.hasPrefix("It applies now: "))
        #expect(!editor.canApply, "the preview no longer stands")
        editor.toggle(.tools, "read")
        await editor.previewChange()
        runner.answering(PeopleVerbs.access("dave", AccessChange(allow: ["tools:edit"]), dryRun: false), .done(stdout: "dave may now edit files\n"))
        await editor.apply()
        #expect(runner.ran.contains(PeopleVerbs.access("dave", AccessChange(allow: ["tools:edit"]), dryRun: false)))
        #expect(model.accessEditor == nil && model.said == "dave may now edit files")
    }

    @Test("A dry run answered after the change moved on never lands: Apply waits for one of the change as it stands")
    func stalePreview() async throws {
        let runner = scriptedPeople()
        let asked = PeopleVerbs.access("dave", AccessChange(allow: ["tools:edit"]), dryRun: true)
        let model = await peopleWindow(runner)
        await model.people.editAccess("dave")
        let editor = try #require(model.accessEditor)
        editor.toggle(.tools, "edit")
        runner.hold(asked)
        let preview = Task { await editor.previewChange() }
        #expect(await eventually { runner.ran.contains(asked) })
        editor.toggle(.tools, "write")
        runner.release(asked)
        await preview.value
        #expect(editor.preview == nil && !editor.canApply)
    }

    @Test("A metered backend by --allow: refused in the CLI's words, nothing applied")
    func metered() async throws {
        let runner = scriptedPeople()
        let model = await peopleWindow(runner)
        await model.people.editAccess("bob")
        let editor = try #require(model.accessEditor)
        #expect(editor.metered.contains("household"))
        editor.add(.backends, "household")
        await editor.previewChange()
        #expect(editor.refusal?.contains("a metered backend is granted with --cloud and a limit") == true)
        #expect(!editor.canApply)
    }

    @Test("The household key: granted with a limit, previewed first; a key sent on stdin alone and cleared; revoke asked first")
    func grant() async throws {
        let runner = scriptedPeople()
        let change = AccessChange(cloud: ["household"], limit: "tokens:2000/week")
        runner.reading(PeopleVerbs.access("bob", change, dryRun: true), fixture("people-access-dry-run.json"))
        let model = await peopleWindow(runner)
        await model.people.grantKey("bob")
        let sheet = try #require(model.keyGrant)
        #expect(sheet.chosen == ["household"] && sheet.amount == "1000" && sheet.period == .month && sheet.unit == "tokens")
        #expect(sheet.backends == ["cloud", "household"])
        sheet.amount = "2000"
        sheet.period = .week
        await sheet.previewGrant()
        #expect(sheet.canGrant)
        let planted = "sk-planted-never-on-a-line"
        sheet.key = planted
        await sheet.addKey()
        #expect(sheet.key.isEmpty)
        #expect(runner.inputs[PeopleVerbs.addKey("openai")] == Data((planted + "\n").utf8))
        #expect(!runner.ran.contains { $0.contains { $0.contains(planted) } }, "a key is never an argument")
        #expect(!model.said.contains(planted))
        await sheet.grant()
        #expect(runner.ran.contains(PeopleVerbs.access("bob", change, dryRun: false)))
        #expect(model.keyGrant == nil)
        model.people.revokeGrant("bob")
        #expect(model.confirming == .revokeGrant("bob"))
        await model.confirm(.revokeGrant("bob"))
        #expect(runner.ran.contains(PeopleVerbs.access("bob", AccessChange(noCloud: true), dryRun: false)))
    }

    @Test("Remove: asked first naming every device and app it revokes; the page closed and read back")
    func remove() async {
        let runner = scriptedPeople()
        runner.answering(PeopleVerbs.remove("bob"), .done(stdout: fixture("people-remove.txt")))
        let model = await peopleWindow(runner)
        await model.people.open("bob")
        model.people.remove("Owner")
        #expect(model.confirming == nil, "the owner is never removed")
        model.people.remove("bob")
        #expect(model.confirming == .removePerson("bob"))
        let words = model.words(.removePerson("bob"))
        #expect(words.body.contains("Bob's phone") && words.body.contains("Bob's Shortcuts"))
        await model.confirm(.removePerson("bob"))
        #expect(runner.ran.contains(PeopleVerbs.remove("bob")))
        #expect(model.people.chosen == nil)
    }

    @Test("Rename: a member by name, the owner by `owner`; the page follows the new name")
    func rename() async {
        let runner = scriptedPeople()
        let model = await peopleWindow(runner)
        await model.people.open("bob")
        model.people.rename("bob")
        #expect(model.sheet == .rename(RenameSubject(.person, "bob")))
        await model.rename(RenameSubject(.person, "bob"), to: "Robert")
        #expect(runner.ran.contains(PeopleVerbs.rename("bob", to: "Robert")))
        #expect(model.people.chosen == "Robert")
        model.people.rename("Owner")
        #expect(model.sheet == .rename(RenameSubject(.owner, "Owner")))
        await model.rename(RenameSubject(.owner, "Owner"), to: "Sam")
        #expect(runner.ran.contains(PeopleVerbs.rename("owner", to: "Sam")))
    }

    @Test("Pair a device for a member: 10d's sheet, its code minted --for them")
    func pair() async throws {
        let runner = scriptedPeople()
        runner.reading(PeopleVerbs.pair(for: "bob"), fixture("devices-pair.json"))
        let model = await peopleWindow(runner)
        await model.people.pairDevice(for: "bob")
        #expect(runner.ran.contains(PeopleVerbs.pair(for: "bob")))
        #expect(try #require(model.pairing).title.contains("bob"))
        await model.closePairing()
    }

    @Test("A member's app: its scope editor capped at their access, what it holds beyond it marked, in Apps too")
    func appCeiling() async throws {
        let model = await opened(scriptedPeople(), at: .apps, now: peopleNow)
        let row = try #require(model.apps.rows.first { $0.name == "Bob's Shortcuts" })
        #expect(row.beyond == "Beyond bob’s access: \(AppScope(tools: ["read"]).words)")
        #expect(model.apps.rows.first { $0.name == "Shortcuts" }?.beyond == "")
        model.apps.scope("Bob's Shortcuts")
        let editor = try #require(model.scopeEditor)
        #expect(await eventually { model.people.list != nil })
        #expect(editor.ceiling == "It can never pass bob’s access: \(AppScope(backends: ["actor"], tools: ["outbound"], commands: ["models list", "models status", "embed list", "embed query", "graph list", "graph query"], tasks: ["goal"]).words).")
        #expect(editor.beyond == row.beyond)
        model.closeScope()
    }

    @Test("Task limits: config set, read back, an unchanged value runs nothing; forget the standing answers asked first")
    func tasksAndGrants() async {
        let runner = scriptedPeople()
        let model = await peopleWindow(runner)
        await model.people.open("bob")
        await model.people.setTaskLimit(.queuePerMember, to: "10")
        #expect(!runner.ran.contains { $0.first == "config" && $0.dropFirst().first == "set" })
        await model.people.setTaskLimit(.memberSlots, to: "2")
        #expect(runner.ran.contains(PeopleVerbs.setTaskLimit(.memberSlots, to: "2")))
        #expect(model.said == "tasks.member_slots is 2: applies now")
        model.people.forgetGrants("bob")
        #expect(model.confirming == .forgetGrants("bob"))
        await model.confirm(.forgetGrants("bob"))
        #expect(runner.ran.contains(PeopleVerbs.forgetGrants("bob")))
    }
}

@MainActor
@Suite("People never reads contents (GUI 10c)", .timeLimit(.minutes(1)))
struct PeopleContentsTests {
    @Test("Every line People runs over every state is a people, usage, key, device, app, serve or config line -- never chats, knowledge or a task's")
    func allowlist() async throws {
        let runner = scriptedPeople()
        runner.answering(PeopleVerbs.add("bob", preset: "family", dryRun: false), .done(stdout: fixture("people-add-family.json")))
        let model = await peopleWindow(runner)
        for name in ["bob", "carol", "dave", "erin"] { await model.people.open(name) }
        await model.people.choose(period: .day)
        model.people.add()
        model.addPerson?.name = "bob"
        await model.addPerson?.previewAdd()
        await model.addPerson?.add()
        await model.people.editAccess("dave")
        model.accessEditor?.toggle(.tools, "edit")
        await model.accessEditor?.previewChange()
        model.closePeopleSheet()
        await model.people.grantKey("bob")
        model.keyGrant?.key = "k"
        await model.keyGrant?.addKey()
        model.closePeopleSheet()
        await model.people.setTaskLimit(.perMember, to: "2")
        await model.confirm(.removePerson("erin"))
        model.go(.activity)
        await model.activity.read()
        let strays = runner.ran.filter { !peopleMayRun($0) }
        #expect(strays.isEmpty, "\(strays)")
        #expect(!runner.ran.contains { ["chats", "knowledge", "task", "recall", "embed"].contains($0.first ?? "") })
        #expect(runner.binaries.allSatisfy { $0 == localBinary })
    }

    @Test("A field the binary adds -- a chat's title, say -- never reaches a line People draws")
    func planted() async throws {
        let planted = "PLANTED-CHAT-TITLE"
        var text = fixture("people-list.json")
        text = text.replacingOccurrences(of: "\"keeps\": true,", with: "\"keeps\": true, \"last_chat\": \"\(planted)\",")
        #expect(text.contains(planted))
        let model = await peopleWindow(scriptedPeople(list: text))
        for name in ["bob", "dave", "erin"] {
            await model.people.open(name)
            let drawn = model.people.rows.flatMap { [$0.name, $0.standing, $0.devices, $0.use, $0.drift] }
                + (model.people.grantLines + model.people.deviceLines + model.people.appLines + model.people.keyLines
                    + model.people.usageLines + model.people.dataLines + [model.people.grantLine]).map(\.text)
                + model.people.accessParts.map(\.items) + [model.people.subtitle]
            #expect(!drawn.contains { $0.contains(planted) })
        }
    }

    @Test("Activity marks a metered backend's use billed, from usage")
    func billed() async {
        let runner = scriptedPeople()
        let model = await peopleWindow(runner)
        model.go(.activity)
        await model.activity.read()
        #expect(runner.ran.contains(PeopleVerbs.usage))
        #expect(model.people.usage?.value?.meteredBackends == ["household"])
    }
}
