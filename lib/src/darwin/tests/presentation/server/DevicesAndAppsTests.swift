import BusinessReads
import CoreImage
import DataProtocol
import BusinessServer
import Foundation
import InfrastructureProcess
import PresentationServer
import Testing

@testable import PresentationServer

/// Two minutes after the recorded code was minted.
let recordedNow = PairingTicket.time("2026-12-08T09:28:05Z")!

/// The world Devices and Apps read: the Server place's, and the recorded
/// devices, apps, pairings and offer, each family's verbs as completion
/// answers them.
@MainActor
func scriptedDevices(
    devices: String = "devices-list.json", apps: String = "apps-list.json", pending: String = "devices-pending.json",
    deviceVerbs: String = fixture("complete-devices.txt"), appVerbs: String = fixture("complete-apps.txt")
) -> ScriptedRunner {
    let runner = scripted()
    runner.reading(ServerVerbs.devices, fixture(devices))
    runner.reading(ServerVerbs.apps, fixture(apps))
    runner.reading(ServerVerbs.pending, fixture(pending))
    runner.reading(ServerVerbs.pair, fixture("devices-pair.json"))
    runner.answering(ServerVerbs.verbs(of: "devices"), .done(stdout: deviceVerbs))
    runner.answering(ServerVerbs.verbs(of: "apps"), .done(stdout: appVerbs))
    return runner
}

@MainActor
func opened(
    _ runner: ScriptedRunner, at place: ServerPlace, pairingInterval: Duration = .seconds(3600),
    now: Date = recordedNow
) async -> ServerWindowViewModel {
    let model = ServerWindowViewModel(
        runner: runner, remembered: place.rawValue, interval: .seconds(3600), pairingInterval: pairingInterval, now: { now })
    model.locate = { LocalBinary(url: localBinary, versionLine: "apogee 0.2.4 (release)", identity: "a") }
    await model.opened()
    return model
}

@MainActor
@Suite("Devices' states (GUI 10d)", .timeLimit(.minutes(1)))
struct DevicesStatesTests {
    @Test("Devices lists the paired devices -- whose, when, their apps, the mark -- and the codes waiting")
    func listed() async {
        let model = await opened(scriptedDevices(), at: .devices)
        let devices = model.devices
        #expect(devices.fallback == nil)
        #expect(devices.rows.map(\.name) == ["Sam's iPhone", "iPad"])
        #expect(devices.rows.first?.detail.hasPrefix("Owner · paired ") == true)
        #expect(devices.rows.first?.apps == ["Shortcuts"] && devices.rows.first?.detail.hasSuffix("apps: Shortcuts") == true)
        #expect(devices.rows.map(\.admin) == [false, true])
        #expect(devices.waiting.map(\.id) == ["cd692d4f"])
        #expect(devices.waiting.first?.words.contains("Waiting to pair Work Mac") == true)
        #expect(devices.waiting.first?.words.hasSuffix("5 tries left") == true)
        #expect(devices.empty.isEmpty)
        #expect(devices.canMark && devices.canRename && devices.canCancel)
    }

    @Test("Nothing paired: the line that says a code shows here alone")
    func empty() async {
        let model = await opened(scriptedDevices(devices: "devices-list-empty.json"), at: .devices)
        #expect(model.devices.rows.isEmpty && model.devices.empty == DevicesViewModel.emptyLine)
    }

    @Test("A refused read is drawn in the CLI's words")
    func refused() async {
        let runner = scriptedDevices()
        runner.refusing(ServerVerbs.devices, exit: 1, stderr: "apogee devices: devices.json is unreadable\n")
        let model = await opened(runner, at: .devices)
        #expect(model.devices.fallback?.contains("devices.json is unreadable") == true)
    }

    @Test("An older apogee: Devices' and Apps' fallback lines, never an error")
    func older() async {
        let runner = scriptedDevices(deviceVerbs: "", appVerbs: "")
        runner.refusing(ServerVerbs.devices, exit: 109, stderr: olderRefusal)
        runner.refusing(ServerVerbs.apps, exit: 109, stderr: olderRefusal)
        let model = await opened(runner, at: .devices)
        #expect(model.devices.fallback == DevicesViewModel.olderLine)
        model.go(.apps)
        #expect(await eventually { model.apps.fallback == AppsViewModel.olderLine })
    }

    @Test("A binary without 62g's mark: no control, the mark's fallback line; without 62h's, no Rename and no Cancel")
    func olderVerbs() async {
        let model = await opened(scriptedDevices(deviceVerbs: "pair\nlist\nrevoke\n", appVerbs: "pair\nlist\nscope\nrevoke\n"), at: .devices)
        #expect(!model.devices.canMark && !model.devices.canRename && !model.devices.canCancel)
        #expect(DevicesViewModel.olderMarkLine.contains("devices admin arrives with apogee 0.2.4"))
        #expect(!model.apps.canRename)
    }

    @Test("Its reads are Devices' own: Server's are not polled while Devices shows")
    func readsByPlace() async {
        let runner = scriptedDevices()
        let model = await opened(runner, at: .devices)
        #expect(runner.count(ServerVerbs.devices) == 1)
        #expect(runner.count(ServerVerbs.apps) == 0)
        model.go(.apps)
        #expect(await eventually { runner.count(ServerVerbs.apps) == 1 })
    }
}

@MainActor
@Suite("Devices' and Apps' changes (GUI 10d)", .timeLimit(.minutes(1)))
struct DevicesChangesTests {
    @Test("Revoke is asked first, naming the apps that go with it; the answer runs devices revoke and reads both back")
    func revokeDevice() async {
        let runner = scriptedDevices()
        let model = await opened(runner, at: .devices)
        model.devices.revoke("Sam's iPhone")
        #expect(model.confirming == .revokeDevice("Sam's iPhone"))
        let words = model.words(.revokeDevice("Sam's iPhone"))
        #expect(words.title == "Revoke Sam's iPhone?" && words.body.contains("Its apps go with it: Shortcuts.") && words.destructive)
        #expect(!model.words(.revokeDevice("iPad")).body.contains("apps go"))
        #expect(!runner.ran.contains(ServerVerbs.revokeDevice("Sam's iPhone")))
        let reads = (runner.count(ServerVerbs.devices), runner.count(ServerVerbs.apps))
        await model.confirm(.revokeDevice("Sam's iPhone"))
        #expect(model.confirming == nil)
        #expect(runner.ran.contains(["devices", "revoke", "--", "Sam's iPhone"]))
        #expect(runner.count(ServerVerbs.devices) == reads.0 + 1 && runner.count(ServerVerbs.apps) == reads.1 + 1)
    }

    @Test("An app's revoke is asked first too")
    func revokeApp() async {
        let runner = scriptedDevices()
        let model = await opened(runner, at: .apps)
        model.apps.revoke("Notes")
        #expect(model.confirming == .revokeApp("Notes"))
        #expect(model.words(.revokeApp("Notes")).body.contains("pairs again at this Mac"))
        await model.confirm(.revokeApp("Notes"))
        #expect(runner.ran.contains(["apps", "revoke", "--", "Notes"]))
    }

    @Test("The mark: on asked first, saying what it allows; off at once; each read back")
    func mark() async {
        let runner = scriptedDevices()
        let model = await opened(runner, at: .devices)
        await model.devices.setMark("Sam's iPhone", on: true)
        #expect(model.confirming == .markAdmin("Sam's iPhone"))
        #expect(model.words(.markAdmin("Sam's iPhone")).body.contains("change the config, pair and revoke devices"))
        #expect(!runner.ran.contains(ServerVerbs.mark("Sam's iPhone", on: true)))
        await model.confirm(.markAdmin("Sam's iPhone"))
        #expect(runner.ran.contains(["devices", "admin", "--", "Sam's iPhone", "on"]))
        let reads = runner.count(ServerVerbs.devices)
        await model.devices.setMark("iPad", on: false)
        #expect(runner.ran.contains(["devices", "admin", "--", "iPad", "off"]))
        #expect(runner.count(ServerVerbs.devices) == reads + 1)
    }

    @Test("Rename: the sheet for its subject; devices rename or apps rename, read back; empty or unchanged runs nothing")
    func rename() async {
        let runner = scriptedDevices()
        let model = await opened(runner, at: .devices)
        model.devices.rename("iPad")
        #expect(model.sheet == .rename(RenameSubject(.device, "iPad")))
        await model.rename(RenameSubject(.device, "iPad"), to: "  Kitchen iPad ")
        #expect(model.sheet == nil)
        #expect(runner.ran.contains(["devices", "rename", "--", "iPad", "Kitchen iPad"]))
        await model.rename(RenameSubject(.app, "Notes"), to: "Jot")
        #expect(runner.ran.contains(["apps", "rename", "--", "Notes", "Jot"]))
        let before = runner.ran.count
        await model.rename(RenameSubject(.device, "iPad"), to: "iPad")
        await model.rename(RenameSubject(.device, "iPad"), to: "  ")
        #expect(runner.ran.count == before)
    }

    @Test("A waiting code withdrawn: devices pending cancel, read back")
    func cancel() async {
        let runner = scriptedDevices()
        let model = await opened(runner, at: .devices)
        await model.devices.cancel("cd692d4f")
        #expect(runner.ran.contains(["devices", "pending", "cancel", "--", "cd692d4f"]))
        await model.apps.cancel("3b87a6e4")
        #expect(runner.ran.contains(["devices", "pending", "cancel", "--", "3b87a6e4"]))
    }

    @Test("A refused change is said in the CLI's words")
    func refusedChange() async {
        let runner = scriptedDevices()
        runner.answering(
            ServerVerbs.renameDevice("iPad", to: "Sam's iPhone"),
            .failed(exit: .init(reason: .exited, status: 1), stderrTail: BoundedTailBox.tail("apogee devices: the name 'Sam's iPhone' is taken\n")))
        let model = await opened(runner, at: .devices)
        await model.rename(RenameSubject(.device, "iPad"), to: "Sam's iPhone")
        #expect(model.said.hasPrefix("That didn't work: apogee devices: the name 'Sam's iPhone' is taken"))
    }

    @Test("A change made while another runs waits its turn")
    func queued() async {
        let runner = scriptedDevices()
        let model = await opened(runner, at: .devices)
        runner.hold(ServerVerbs.revokeApp("Notes"))
        let first = Task { await model.confirm(.revokeApp("Notes")) }
        #expect(await eventually { runner.ran.contains(ServerVerbs.revokeApp("Notes")) })
        let second = Task { await model.devices.cancel("cd692d4f") }
        try? await Task.sleep(for: .milliseconds(100))
        #expect(!runner.ran.contains(ServerVerbs.cancel("cd692d4f")))
        runner.release(ServerVerbs.revokeApp("Notes"))
        await first.value
        await second.value
        #expect(runner.ran.firstIndex(of: ServerVerbs.revokeApp("Notes"))! < runner.ran.firstIndex(of: ServerVerbs.cancel("cd692d4f"))!)
    }
}

@MainActor
@Suite("Apps and the scope editor (GUI 10d)", .timeLimit(.minutes(1)))
struct AppsScopeTests {
    @Test("Apps shows each scope in plain words beside what the app asked for")
    func listed() async {
        let model = await opened(scriptedDevices(apps: "apps-list-requested-handmade.json"), at: .apps)
        let rows = model.apps.rows
        #expect(rows.map(\.name) == ["Shortcuts", "Notes"])
        #expect(rows.first?.detail.hasPrefix("on Sam's iPhone · Owner · last seen") == true)
        #expect(rows.first?.may == "May use models: actor · tool classes: client, read")
        #expect(rows.first?.asks == "Asks for: tool classes: outbound · commands: models list")
        #expect(rows.last?.asks == "")
    }

    @Test("An app's code waiting is listed with Cancel; nothing paired says how an app pairs")
    func waitingAndEmpty() async {
        let model = await opened(scriptedDevices(apps: "apps-list-waiting.json"), at: .apps)
        #expect(model.apps.waiting.first?.words.hasPrefix("Waiting to pair Raycast on this machine") == true)
        let empty = await opened(scriptedDevices(apps: "apps-list-empty.json"), at: .apps)
        #expect(empty.apps.empty == AppsViewModel.emptyLine)
    }

    @Test("The scope editor: part by part, what it asks for, Grant, an item added and one taken away -- each read back")
    func editor() async {
        let runner = scriptedDevices(apps: "apps-list-requested-handmade.json")
        let model = await opened(runner, at: .apps)
        model.apps.scope("Shortcuts")
        let editor = try! #require(model.scopeEditor)
        #expect(model.sheet == .scope(app: "Shortcuts"))
        #expect(editor.subtitle == "on Sam's iPhone · Owner’s")
        #expect(editor.rows.map(\.title) == ["Models", "Collections", "Tool classes", "Commands", "Task kinds"])
        #expect(editor.rows.first { $0.part == .tools }?.asks == ["outbound"])
        #expect(editor.ceiling == "The owner’s app: nothing caps it but what you approve.")
        #expect(editor.canGrant)
        let reads = runner.count(ServerVerbs.apps)
        await editor.grant()
        #expect(runner.ran.contains(["apps", "scope", "--grant-requested", "--", "Shortcuts"]))
        #expect(runner.count(ServerVerbs.apps) == reads + 1)
        await editor.add(.collections, " notes ")
        #expect(runner.ran.contains(["apps", "scope", "--allow", "collection:notes", "--output-format", "text", "--", "Shortcuts"]))
        await editor.remove(.tools, "read")
        #expect(runner.ran.contains(["apps", "scope", "--deny", "tools:read", "--output-format", "text", "--", "Shortcuts"]))
        let before = runner.ran.count
        await editor.add(.backends, "actor")
        await editor.add(.backends, "  ")
        #expect(runner.ran.count == before, "an item it has, or nothing typed, runs nothing")
        model.closeScope()
        #expect(model.scopeEditor == nil && model.sheet == nil)
    }

    @Test("An app that asks for nothing more offers no Grant")
    func noGrant() async {
        let model = await opened(scriptedDevices(), at: .apps)
        model.apps.scope("Notes")
        #expect(model.scopeEditor?.canGrant == false)
    }
}

@MainActor
@Suite("The pairing sheet (GUI 10d)", .timeLimit(.minutes(1)))
struct PairingSheetTests {
    @Test("Pair: the code, the QR payload, where, the pin, the CLI's expiry counted down; read back until redeemed, then Paired as")
    func paired() async throws {
        let runner = scriptedDevices()
        let model = await opened(runner, at: .devices, pairingInterval: .milliseconds(10))
        await model.devices.pair()
        let sheet = try #require(model.pairing)
        #expect(model.sheet == .pair)
        #expect(sheet.step == .waiting)
        #expect(sheet.code == "FIXTR-PLACE")
        #expect(sheet.qrPayload?.contains("FIXTUREPLACEHOLDERSECRET00") == true)
        #expect(sheet.whereLine == "192.0.2.10, 192.0.2.11 · port 8080")
        #expect(sheet.pin.hasPrefix("sha256//"))
        #expect(sheet.expiryWords(at: recordedNow) == "Expires in 8:00")
        #expect(sheet.expiryWords(at: recordedNow.addingTimeInterval(600)) == PairingViewModel.expiredLine)
        #expect(sheet.words == PairingViewModel.waitingWords)
        #expect(await eventually { runner.count(ServerVerbs.pending) >= 2 }, "read back while it waits")
        runner.reading(ServerVerbs.pending, fixture("devices-pending-redeemed-handmade.json"))
        #expect(await eventually { sheet.step == .paired("Work Mac") })
        #expect(sheet.words == "Paired as Work Mac.")
        let reads = runner.count(ServerVerbs.pending)
        try? await Task.sleep(for: .milliseconds(60))
        #expect(runner.count(ServerVerbs.pending) == reads, "no read-back once paired")
        await model.closePairing()
        #expect(!runner.ran.contains { $0.starts(with: ["devices", "pending", "cancel"]) }, "a redeemed code is not withdrawn")
        #expect(model.pairing == nil && model.sheet == nil)
    }

    @Test("Cancel withdraws a code still waiting, and the sheet's code is gone")
    func cancelled() async throws {
        let runner = scriptedDevices()
        let model = await opened(runner, at: .devices)
        await model.openPairing()
        let sheet = try #require(model.pairing)
        await model.closePairing()
        #expect(runner.ran.contains(["devices", "pending", "cancel", "--", "cd692d4f"]))
        #expect(sheet.code == nil && sheet.qrPayload == nil && sheet.step == .closed)
    }

    @Test("Past the CLI's expiry the sheet says so and stops reading")
    func expired() async throws {
        let runner = scriptedDevices()
        let model = await opened(runner, at: .devices, pairingInterval: .milliseconds(10), now: recordedNow.addingTimeInterval(3600))
        await model.openPairing()
        let sheet = try #require(model.pairing)
        #expect(await eventually { sheet.step == .ended(PairingViewModel.expiredLine) })
        #expect(runner.count(ServerVerbs.pending) == 0)
    }

    @Test("A code withdrawn elsewhere ends the sheet in words")
    func endedElsewhere() async throws {
        let runner = scriptedDevices(pending: "devices-pending-ended.json")
        let model = await opened(runner, at: .devices, pairingInterval: .milliseconds(10))
        await model.openPairing()
        let sheet = try #require(model.pairing)
        #expect(await eventually { if case .ended = sheet.step { true } else { false } })
        #expect(sheet.words.contains("withdrawn"))
    }

    @Test("Against a binary without devices pair: the fallback line; a refusal in the CLI's words")
    func olderAndRefused() async throws {
        let runner = scriptedDevices()
        runner.refusing(ServerVerbs.pair, exit: 109, stderr: olderRefusal)
        let model = await opened(runner, at: .devices)
        await model.openPairing()
        #expect(model.pairing?.step == .older && model.pairing?.words == PairingViewModel.olderLine)
        await model.closePairing()
        runner.refusing(ServerVerbs.pair, exit: 1, stderr: "apogee devices: no address to offer\n")
        await model.openPairing()
        #expect(model.pairing?.words.contains("no address to offer") == true)
    }

    @Test("The pair waits its turn behind a change")
    func pairQueued() async {
        let runner = scriptedDevices()
        let model = await opened(runner, at: .devices)
        runner.hold(ServerVerbs.revokeApp("Notes"))
        let first = Task { await model.confirm(.revokeApp("Notes")) }
        #expect(await eventually { runner.ran.contains(ServerVerbs.revokeApp("Notes")) })
        let pair = Task { await model.openPairing() }
        try? await Task.sleep(for: .milliseconds(100))
        #expect(!runner.ran.contains(ServerVerbs.pair))
        runner.release(ServerVerbs.revokeApp("Notes"))
        await first.value
        await pair.value
        #expect(runner.ran.contains(ServerVerbs.pair))
    }

    @Test("The QR code is drawn from the payload's exact bytes: read back, it is the payload")
    func qrCode() throws {
        let payload = try #require(PairingTicket(document: ReadDocument(text: fixture("devices-pair.json"))!)?.qrPayload)
        let image = try #require(PairingQRCode.image(for: payload))
        let detector = try #require(
            CIDetector(ofType: CIDetectorTypeQRCode, context: nil, options: [CIDetectorAccuracy: CIDetectorAccuracyHigh]))
        let found = detector.features(in: CIImage(cgImage: image)).compactMap { ($0 as? CIQRCodeFeature)?.messageString }
        #expect(found == [payload])
    }
}

@MainActor
@Suite("Secrets and the local binary (GUI 10d)", .timeLimit(.minutes(1)))
struct DevicesSecretsTests {
    @Test("After the sheet closes, the code and the payload's secret are in no view-model")
    func noCodeAfterClose() async throws {
        let model = await opened(scriptedDevices(), at: .devices)
        await model.openPairing()
        #expect(model.pairing?.code == "FIXTR-PLACE")
        var open = ""
        dump(model, to: &open)
        #expect(open.contains("FIXTR-PLACE") == false, "the ticket never dumps its code, even while shown")
        await model.closePairing()
        model.go(.apps)
        _ = await eventually { model.apps.list != nil }
        var dumped = ""
        dump(model, to: &dumped)
        dump(model.devices, to: &dumped)
        dump(model.apps, to: &dumped)
        for secret in ["FIXTR-PLACE", "FIXTUREPLACEHOLDERSECRET00"] {
            #expect(!dumped.contains(secret))
            #expect(!model.said.contains(secret) && model.working?.contains(secret) != true)
        }
        #expect(model.pairing == nil)
    }

    @Test("Never the port: every read and change of Devices and Apps runs this Mac's binary over the runner")
    func localOnly() async {
        let runner = scriptedDevices()
        let model = await opened(runner, at: .devices, pairingInterval: .milliseconds(10))
        await model.openPairing()
        await model.closePairing()
        await model.confirm(.revokeDevice("iPad"))
        model.apps.scope("Notes")
        await model.scopeEditor?.add(.tools, "read")
        #expect(runner.binaries.allSatisfy { $0 == localBinary })
        #expect(runner.ran.allSatisfy { ["devices", "apps", "serve", "config", "people", "__complete"].contains($0.first ?? "") })
    }

    @Test("No code- or secret-shaped value in the fixtures or the previews but the one marked placeholder")
    func placeholdersOnly() throws {
        let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("../../..").standardized
        let folders = ["tests/business/server/Fixtures", "source/presentation/server/Previews"]
        var texts: [(String, String)] = []
        for folder in folders {
            let url = root.appendingPathComponent(folder)
            for name in try FileManager.default.contentsOfDirectory(atPath: url.path) {
                texts.append((name, try String(contentsOf: url.appendingPathComponent(name), encoding: .utf8)))
            }
        }
        #expect(texts.count > 10, "the folders were read")
        let code = try Regex(#"\b[A-Z0-9]{5}-[A-Z0-9]{5}\b"#)
        let secret = try Regex(#"secret\\?"\s*:\s*\\?"([^"\\]*)"#)
        for (name, text) in texts {
            for match in text.matches(of: code) {
                #expect(text[match.range] == "FIXTR-PLACE", "\(name): \(text[match.range])")
            }
            for match in text.matches(of: secret) {
                let value = String(text[match.range]).split(separator: "\"").last.map(String.init) ?? ""
                #expect(value.contains("FIXTUREPLACEHOLDERSECRET00"), "\(name): \(text[match.range])")
            }
        }
    }

    @Test("The window's server modules write no log line: nothing in them logs or prints")
    func noLogs() throws {
        let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("../../..").standardized
        for folder in ["source/presentation/server", "source/business/server"] {
            let enumerator = FileManager.default.enumerator(atPath: root.appendingPathComponent(folder).path)
            while let name = enumerator?.nextObject() as? String {
                guard name.hasSuffix(".swift") else { continue }
                let text = try String(contentsOf: root.appendingPathComponent(folder).appendingPathComponent(name), encoding: .utf8)
                for word in ["Logger(", "os_log", "NSLog(", "print(", "UserDefaults"] {
                    #expect(!text.contains(word), "\(folder)/\(name) names \(word)")
                }
            }
        }
    }
}

