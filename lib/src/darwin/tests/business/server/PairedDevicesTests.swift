import BusinessReads
import DataProtocol
import Foundation
import InfrastructureProcess
import Testing

@testable import BusinessServer

/// Devices and Apps' documents (GUI 10d), read as the binary prints them --
/// recorded by `scripts/refresh-server-fixtures.sh`, the redeemed pairing and
/// the app asking for more by hand.
@Suite("Devices and Apps' documents")
struct PairedDevicesTests {
    @Test("devices list: the devices apart from their apps, each app by the device it runs on, the mark, the waiting pairing")
    func devices() throws {
        let list = PairedDevices(document: document("devices-list.json"))
        #expect(list.devices.map(\.name) == ["Sam's iPhone", "iPad"], "an app's row is not a device")
        #expect(list.apps(on: "Sam's iPhone") == ["Shortcuts"])
        #expect(list.apps(on: "iPad").isEmpty)
        let iPad = try #require(list.devices.last)
        #expect(iPad.admin == true && iPad.adminSince != nil)
        #expect(list.devices.first?.admin == false)
        #expect(iPad.person == "Owner" && iPad.kind == "script" && !iPad.pairedAt.isEmpty && !iPad.lastSeen.isEmpty)
        let waiting = try #require(list.pending.first)
        #expect(waiting.kind == "device" && waiting.name == "Work Mac" && waiting.state == "waiting" && waiting.isWaiting)
        #expect(waiting.attemptsLeft == 5 && waiting.pairedAs == nil && !waiting.id.isEmpty)
    }

    @Test("an older binary's device rows carry no mark: the mark is unknown, never off")
    func unmarkedOlder() {
        let text = #"{"object":"list","data":[{"object":"device","name":"phone","kind":"device","paired_at":"x","last_seen":"y"}]}"#
        let list = PairedDevices(document: ReadDocument(text: text)!)
        #expect(list.devices.first?.admin == nil)
        #expect(list.pending.isEmpty, "no pending array before the CLI's 62h")
    }

    @Test("empty lists: nothing paired, nothing waiting")
    func empty() {
        #expect(PairedDevices(document: document("devices-list-empty.json")).devices.isEmpty)
        #expect(PairedApps(document: document("apps-list-empty.json")).apps.isEmpty)
    }

    @Test("apps list: each app's device, person and scope; nothing asked beyond it")
    func apps() throws {
        let list = PairedApps(document: document("apps-list.json"))
        #expect(list.apps.map(\.name) == ["Shortcuts", "Notes"])
        let shortcuts = try #require(list.apps.first)
        #expect(shortcuts.device == "Sam's iPhone" && shortcuts.person == "Owner")
        #expect(shortcuts.scope.tools == ["client", "read"] && shortcuts.scope.backends == ["actor"])
        #expect(shortcuts.requested == nil && !shortcuts.asksMore)
        let notes = try #require(list.apps.last)
        #expect(notes.device == "this machine" && notes.scope.collections == ["notes"] && notes.scope.tasks == ["goal"])
    }

    @Test("an app asking for more: what it asked beside what it has, and the part not granted")
    func asks() throws {
        let app = try #require(PairedApps(document: document("apps-list-requested-handmade.json")).apps.first)
        #expect(app.requested?.tools == ["client", "read", "outbound"])
        #expect(app.asksFor.tools == ["outbound"] && app.asksFor.commands == ["models list"])
        #expect(app.asksMore)
    }

    @Test("an app's pairing waits with the scope it will mint")
    func appWaiting() throws {
        let row = try #require(PairedApps(document: document("apps-list-waiting.json")).pending.first)
        #expect(row.kind == "app" && row.name == "Raycast" && row.on == "this machine" && row.isWaiting)
        #expect(row.scope?.tools == ["client", "edit"])
    }

    @Test("devices pending: every pairing and how it ended; a redeemed one names what it paired as")
    func pending() throws {
        let ended = PendingPairings(document: document("devices-pending-ended.json"))
        #expect(ended.rows.map(\.state) == ["cancelled", "waiting"])
        let redeemed = try #require(PendingPairings(document: document("devices-pending-redeemed-handmade.json")).rows.first)
        #expect(redeemed.state == "redeemed" && redeemed.pairedAs == "Work Mac" && !redeemed.isWaiting)
    }

    @Test("a scope's items as --allow and --deny take them: backend:, collection:, tools:, command:, task:")
    func scopeItems() {
        #expect(AppScope.Part.backends.item("actor") == "backend:actor")
        #expect(AppScope.Part.collections.item("notes") == "collection:notes")
        #expect(AppScope.Part.tools.item("read") == "tools:read")
        #expect(AppScope.Part.commands.item("models list") == "command:models list")
        #expect(AppScope.Part.tasks.item("goal") == "task:goal")
        #expect(AppScope.Part.tasks.item("recipe:nightly") == "task:recipe:nightly")
        #expect(AppScope.Part.allCases.map(\.rawValue) == ["backends", "collections", "tools", "commands", "tasks"])
    }
}

/// The pairing offer (GUI 10d): the one document that carries a live code.
@Suite("The pairing ticket")
struct PairingTicketTests {
    @Test("the offer, typed: the code, the QR payload's exact string, where, the pin, the CLI's expiry, the pending row's id")
    func offer() throws {
        let ticket = try #require(PairingTicket(document: document("devices-pair.json")))
        #expect(ticket.code == "FIXTR-PLACE")
        #expect(ticket.qrPayload?.contains(#""apogee_pair":1"#) == true)
        #expect(ticket.addresses == ["192.0.2.10", "192.0.2.11"] && ticket.port == 8080)
        #expect(ticket.pin.hasPrefix("sha256//"))
        #expect(ticket.expires == "2026-12-08T09:36:05Z" && ticket.expiresAt != nil)
        #expect(ticket.pendingID == "cd692d4f" && ticket.name == "Work Mac")
    }

    @Test("a document that is not an offer makes no ticket; one without a QR makes a ticket with none")
    func notAnOffer() throws {
        #expect(PairingTicket(document: document("devices-list.json")) == nil)
        let text = #"{"object":"device.pairing_offer","code":"FIXTR-PLACE","secret":null,"qr_payload":null,"expires_at":"2026-12-08T09:36:05Z","addresses":[],"port":8080,"pin":"p"}"#
        let ticket = try #require(PairingTicket(document: ReadDocument(text: text)!))
        #expect(ticket.qrPayload == nil && ticket.pendingID.isEmpty)
    }

    @Test("a ticket never says its code or payload when printed, dumped or interpolated")
    func redacted() throws {
        let ticket = try #require(PairingTicket(document: document("devices-pair.json")))
        var dumped = ""
        dump(ticket, to: &dumped)
        for text in ["\(ticket)", String(reflecting: ticket), dumped] {
            #expect(!text.contains("FIXTR-PLACE") && !text.contains("FIXTUREPLACEHOLDERSECRET00"), "\(text)")
        }
    }
}

/// The argv Devices and Apps run: each a verb a person types, every name after `--`.
@Suite("Devices and Apps' lines")
struct DevicesVerbsTests {
    @Test("reads and the pair are the verbs as typed; the runner adds --output-format json")
    func reads() {
        #expect(ServerVerbs.devices == ["devices", "list"])
        #expect(ServerVerbs.apps == ["apps", "list"])
        #expect(ServerVerbs.pending == ["devices", "pending"])
        #expect(ServerVerbs.pair == ["devices", "pair"])
    }

    @Test("every change names its subject after --")
    func changes() {
        #expect(ServerVerbs.revokeDevice("-x") == ["devices", "revoke", "--", "-x"])
        #expect(ServerVerbs.revokeApp("Notes") == ["apps", "revoke", "--", "Notes"])
        #expect(ServerVerbs.renameDevice("iPad", to: "-h") == ["devices", "rename", "--", "iPad", "-h"])
        #expect(ServerVerbs.renameApp("Notes", to: "Jot") == ["apps", "rename", "--", "Notes", "Jot"])
        #expect(ServerVerbs.mark("iPad", on: true) == ["devices", "admin", "--", "iPad", "on"])
        #expect(ServerVerbs.mark("iPad", on: false) == ["devices", "admin", "--", "iPad", "off"])
        #expect(ServerVerbs.cancel("cd692d4f") == ["devices", "pending", "cancel", "--", "cd692d4f"])
        #expect(ServerVerbs.grantRequested("Notes") == ["apps", "scope", "--grant-requested", "--", "Notes"])
        #expect(ServerVerbs.scope("Notes", allow: "tools:read") == ["apps", "scope", "--allow", "tools:read", "--output-format", "text", "--", "Notes"])
        #expect(ServerVerbs.scope("Notes", deny: "task:goal") == ["apps", "scope", "--deny", "task:goal", "--output-format", "text", "--", "Notes"])
    }

    @Test("the reader asks devices list, apps list and devices pending; an older binary's refusal is kept apart")
    func reader() async {
        let runner = ScriptedRunner()
        runner.reading(ServerVerbs.devices, fixture("devices-list.json"))
        runner.reading(ServerVerbs.apps, fixture("apps-list.json"))
        runner.reading(ServerVerbs.pending, fixture("devices-pending.json"))
        let reader = ServerReader(runner: runner, binary: localBinary)
        #expect(await reader.devices().value?.devices.count == 2)
        #expect(await reader.apps().value?.apps.count == 2)
        #expect(await reader.pending().value?.rows.count == 1)
        runner.refusing(ServerVerbs.devices, exit: 109, stderr: fixture("older-refusal-handmade.err"))
        #expect(await reader.devices() == .older)
    }
}
