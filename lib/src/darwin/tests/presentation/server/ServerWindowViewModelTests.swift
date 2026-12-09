import BusinessReads
import BusinessServer
import Foundation
import InfrastructureProcess
import PresentationServer
import Testing

/// The world a test sets: what `serve status`, the service and the config's
/// serve section read, and what `serve` offers.
@MainActor
func scripted(
    status: String = "serve-status-running.json", service: String = "serve-service-running-handmade.json",
    settings: String = "config-get-serve-defaults.json", verbs: String = "activity\nreload\nservice\nstatus\n"
) -> ScriptedRunner {
    let runner = ScriptedRunner()
    runner.reading(ServerVerbs.status, fixture(status))
    runner.reading(ServerVerbs.service, fixture(service))
    runner.reading(ServerVerbs.settings, fixture(settings))
    runner.answering(ServerVerbs.verbs(of: "serve"), .done(stdout: verbs))
    return runner
}

@MainActor
func window(_ runner: ScriptedRunner, remembered: String? = nil, interval: Duration = .seconds(3600)) -> ServerWindowViewModel {
    let model = ServerWindowViewModel(runner: runner, remembered: remembered, interval: interval)
    model.locate = { LocalBinary(url: localBinary, versionLine: "apogee 0.2.4 (release)", identity: "a") }
    return model
}

let olderRefusal = fixture("older-refusal-handmade.err")

@MainActor
@Suite("The Server place's states")
struct ServerStatesTests {
    @Test("Running as a background service: where, who, what, and the service's buttons")
    func running() async {
        let model = window(scripted())
        await model.opened()
        #expect(model.fallback == nil)
        #expect(model.statusFacts.first?.value == "Running")
        #expect(model.statusFacts.contains { $0.label == "Address" && $0.value.hasPrefix("http://127.0.0.1:") })
        #expect(model.statusActs == [.reload])
        #expect(model.serviceFacts.first?.value == "Installed, running")
        #expect(model.serviceActs == [.restart, .stop, .uninstall])
        #expect(model.serviceLine == ServerWindowViewModel.keptLine)
        #expect(model.connectRows.count == 8)
        #expect(model.pendingFacts.isEmpty)
        #expect(model.subtitle == "apogee 0.2.4 (release)")
    }

    @Test("Stopped, its record left: not running, with the record's last words")
    func stopped() async {
        let model = window(scripted(status: "serve-status-stale.json", service: "serve-service-stopped-handmade.json"))
        await model.opened()
        #expect(model.statusFacts.first?.value == "Not running")
        #expect(model.statusFacts.first?.note?.contains("did not stop cleanly") == true)
        #expect(model.statusActs.isEmpty)
        #expect(model.serviceActs == [.start, .uninstall])
    }

    @Test("Not installed: Install, and the line to run serve at a prompt")
    func notInstalled() async {
        let model = window(scripted(status: "serve-status-none.json", service: "serve-service-absent.json"))
        await model.opened()
        #expect(model.serviceActs == [.install])
        #expect(model.serviceLine == "Or run apogee serve at a prompt.")
    }

    @Test("A change waiting for a restart, with the CLI's reason")
    func pending() async {
        let model = window(scripted(status: "serve-status-drift.json", settings: "config-get-serve-set.json"))
        await model.opened()
        #expect(model.pendingFacts.map(\.label) == ["serve.session_ttl"])
        #expect(model.pendingFacts.first?.note?.contains("stop and start serve") == true)
        #expect(model.connectRows.first { $0.key == .sessionTTL }?.owed == true)
        #expect(model.connectRows.first { $0.key == .sessionTTL }?.note == "set in the config · needs a restart")
    }

    @Test("A refused read is said in the CLI's words")
    func refused() async {
        let runner = scripted()
        runner.refusing(ServerVerbs.status, exit: 1, stderr: "error: the server's record is unreadable\n")
        let model = window(runner)
        await model.opened()
        #expect(model.fallback?.contains("the server's record is unreadable") == true)
    }

    @Test("An older apogee: Server's fallback line, never an error, and nothing else read")
    func older() async {
        let runner = scripted(verbs: "")
        runner.refusing(ServerVerbs.status, exit: 109, stderr: olderRefusal)
        let model = window(runner)
        await model.opened()
        #expect(model.fallback == ServerWindowViewModel.olderLine)
        #expect(model.serviceLine == ServerWindowViewModel.olderServiceLine)
        #expect(model.connectLine == ServerWindowViewModel.olderSettingsLine)
        #expect(runner.count(ServerVerbs.service) == 0)
        #expect(runner.count(ServerVerbs.settings) == 0)
    }

    @Test("A binary without the service verbs: its line, and no service read")
    func noServiceVerbs() async {
        let runner = scripted(verbs: "reload\nstatus\n")
        let model = window(runner)
        await model.opened()
        #expect(!model.hasService)
        #expect(model.serviceLine == ServerWindowViewModel.olderServiceLine)
        #expect(model.serviceActs.isEmpty)
        #expect(runner.count(ServerVerbs.service) == 0)
    }

    @Test("A binary without reload offers no Reload")
    func noReload() async {
        let model = window(scripted(verbs: "service\nstatus\n"))
        await model.opened()
        #expect(model.statusActs.isEmpty)
    }

    @Test("A binary without the config's serve section: its line, and no rows")
    func noSettings() async {
        let runner = scripted()
        runner.refusing(ServerVerbs.settings, exit: 109, stderr: "The following arguments were not expected: serve\n")
        let model = window(runner)
        await model.opened()
        #expect(model.connectRows.isEmpty)
        #expect(model.connectLine == ServerWindowViewModel.olderSettingsLine)
    }

    @Test("What serve offers is asked once per binary")
    func verbsOncePerBinary() async {
        let runner = scripted()
        var identity = "a"
        let model = ServerWindowViewModel(runner: runner, interval: .seconds(3600))
        model.locate = { LocalBinary(url: localBinary, versionLine: "apogee 0.2.4", identity: identity) }
        await model.opened()
        await model.refresh()
        #expect(runner.count(ServerVerbs.verbs(of: "serve")) == 1)
        identity = "b"
        await model.refresh()
        #expect(runner.count(ServerVerbs.verbs(of: "serve")) == 2)
    }
}

@MainActor
@Suite("The Server place's changes")
struct ServerChangesTests {
    @Test("A setting is config set serve.<key>, read back: it needs a restart, in the CLI's words")
    func setNeedsRestart() async {
        let runner = scripted()
        let model = window(runner)
        await model.opened()
        runner.reading(ServerVerbs.status, fixture("serve-status-drift.json"))
        runner.reading(ServerVerbs.settings, fixture("config-get-serve-set.json"))
        await model.set(.sessionTTL, to: "5")
        #expect(runner.ran.contains(["config", "set", "--", "serve.session_ttl", "5"]))
        #expect(model.said.hasPrefix("serve.session_ttl is 5: it needs a restart"))
        #expect(model.said.contains("stop and start serve"))
        #expect(model.setting(.sessionTTL) == "5")
    }

    @Test("A setting while nothing runs applies when the server starts")
    func setStopped() async {
        let model = window(scripted(status: "serve-status-none.json", service: "serve-service-absent.json"))
        await model.opened()
        await model.set(.port, to: "8443")
        #expect(model.said == "serve.port is 8443: it applies when the server starts")
    }

    @Test("A setting left as it is runs nothing")
    func setUnchanged() async {
        let runner = scripted()
        let model = window(runner)
        await model.opened()
        await model.set(.port, to: "8080")
        #expect(!runner.ran.contains { $0.first == "config" && $0.dropFirst().first == "set" })
    }

    @Test("A refused change is said in the CLI's words")
    func setRefused() async {
        let runner = scripted()
        let tail = BoundedTailBox.tail("error: serve.port takes 1 to 65535\n")
        runner.answering(["config", "set", "--", "serve.port", "0"], .failed(exit: .init(reason: .exited, status: 2), stderrTail: tail))
        let model = window(runner)
        await model.opened()
        await model.set(.port, to: "0")
        #expect(model.said.hasPrefix("That didn't work: error: serve.port takes 1 to 65535"))
    }

    @Test("Reload says what it applied, from the server's record")
    func reload() async {
        let runner = scripted()
        let model = window(runner)
        await model.opened()
        runner.answering(ServerVerbs.reload, .done(stdout: "reloaded\n"))
        await model.reload()
        #expect(runner.ran.contains(ServerVerbs.reload))
        #expect(!model.said.isEmpty)
    }

    @Test("A change made while another runs waits its turn, and is never dropped")
    func queued() async {
        let runner = scripted()
        let model = window(runner)
        await model.opened()
        runner.hold(ServerVerbs.install)
        let first = Task { await model.install() }
        #expect(await eventually { runner.ran.contains(ServerVerbs.install) })
        #expect(model.changing)
        let second = Task { await model.start() }
        try? await Task.sleep(for: .milliseconds(100))
        #expect(!runner.ran.contains(ServerVerbs.start))
        runner.release(ServerVerbs.install)
        await first.value
        await second.value
        let install = runner.ran.firstIndex(of: ServerVerbs.install)!
        let start = runner.ran.firstIndex(of: ServerVerbs.start)!
        #expect(install < start)
        #expect(!model.changing)
    }

    @Test("Stop, Restart and Remove are asked first, naming what they drop")
    func confirms() async {
        let runner = scripted()
        let model = window(runner)
        await model.opened()
        for kind in [ServerConfirm.stop, .restart, .uninstall] {
            #expect(model.words(kind).body.hasPrefix("Anything connected now is dropped."))
        }
        await model.act(.stop)
        #expect(model.confirming == .stop)
        #expect(!runner.ran.contains(ServerVerbs.stop))
        await model.confirm(.stop)
        #expect(model.confirming == nil)
        #expect(runner.ran.contains(ServerVerbs.stop))
        await model.act(.uninstall)
        model.confirming = nil
        #expect(!runner.ran.contains(ServerVerbs.uninstall))
    }

    @Test("Every change is read back and the offer read again")
    func readBack() async {
        let runner = scripted()
        let model = window(runner)
        await model.opened()
        let reads = runner.count(ServerVerbs.status)
        await model.start()
        #expect(runner.count(ServerVerbs.status) >= reads + 2)
    }
}

@MainActor
@Suite("The window's polls, binary and offer")
struct ServerWindowTests {
    @Test("It polls only while open and visible")
    func polls() async {
        let runner = scripted()
        let model = window(runner, interval: .milliseconds(20))
        #expect(runner.count(ServerVerbs.status) == 0)
        await model.opened()
        let opened = runner.count(ServerVerbs.status)
        #expect(await eventually { runner.count(ServerVerbs.status) > opened + 2 })
        model.visibility(false)
        try? await Task.sleep(for: .milliseconds(60))
        let hidden = runner.count(ServerVerbs.status)
        try? await Task.sleep(for: .milliseconds(120))
        #expect(runner.count(ServerVerbs.status) == hidden)
        model.visibility(true)
        #expect(await eventually { runner.count(ServerVerbs.status) > hidden + 1 })
        model.closed()
        try? await Task.sleep(for: .milliseconds(60))
        let closed = runner.count(ServerVerbs.status)
        try? await Task.sleep(for: .milliseconds(120))
        #expect(runner.count(ServerVerbs.status) == closed)
    }

    @Test("Every read and change runs this Mac's binary, the one locate finds")
    func localBinaryOnly() async {
        let runner = scripted()
        let model = window(runner)
        await model.refreshOffer()
        await model.opened()
        await model.set(.port, to: "9000")
        await model.confirm(.restart)
        #expect(!runner.binaries.isEmpty)
        #expect(runner.binaries.allSatisfy { $0 == localBinary })
    }

    @Test("No binary found: nothing offered, and the window says so")
    func noBinary() async {
        let runner = scripted()
        let model = ServerWindowViewModel(runner: runner)
        await model.refreshOffer()
        #expect(!model.offered)
        await model.opened()
        #expect(model.fallback?.contains("wasn't found") == true)
        #expect(runner.ran.isEmpty)
    }

    @Test("The way in is offered only while this Mac serves, and silent otherwise")
    func offer() async {
        let serving = window(scripted())
        await serving.refreshOffer()
        #expect(serving.offered)
        #expect(ServerKeyMap.wayIn(offered: serving.offered).map(\.symbols) == ["⌥⌘S"])
        #expect(ServerKeyMap.wayIn(offered: serving.offered).map(\.label) == ["Apogee Server…"])

        let idle = window(scripted(status: "serve-status-none.json", service: "serve-service-absent.json"))
        await idle.refreshOffer()
        #expect(!idle.offered)
        #expect(ServerKeyMap.wayIn(offered: idle.offered).isEmpty)

        let runner = scripted(verbs: "")
        runner.refusing(ServerVerbs.status, exit: 109, stderr: olderRefusal)
        let older = window(runner)
        await older.refreshOffer()
        #expect(!older.offered)
        #expect(older.said.isEmpty)
    }

    @Test("Opted in by the config alone, this Mac serves")
    func optedIn() async {
        let model = window(
            scripted(status: "serve-status-none.json", service: "serve-service-absent.json", settings: "config-get-serve-set.json"))
        await model.refreshOffer()
        #expect(model.offered)
    }

    @Test("The offer gone while open: the window stays and says so")
    func gone() async {
        let runner = scripted()
        let model = window(runner)
        await model.refreshOffer()
        await model.opened()
        runner.reading(ServerVerbs.status, fixture("serve-status-none.json"))
        runner.reading(ServerVerbs.service, fixture("serve-service-absent.json"))
        await model.refreshOffer()
        #expect(model.offerGone)
        #expect(model.isOpen)
        model.closed()
        #expect(!model.offerGone)
    }

    @Test("Its route is its own, remembered; a place not built opens Server")
    func route() async {
        var remembered: [ServerPlace] = []
        let model = window(scripted(), remembered: "settings")
        model.remember = { remembered.append($0) }
        #expect(model.route == .server)
        #expect(ServerPlace.remembered("server") == .server)
        #expect(ServerPlace.remembered("devices") == .devices)
        #expect(ServerPlace.remembered(nil) == .server)
        model.go(.server)
        #expect(remembered.isEmpty)
        model.go(.apps)
        #expect(remembered == [.apps])
    }

    @Test("Its keys: ⌘1 Server, ⌘2 Devices, ⌘3 Apps (10d), ⌘4 Activity, ⌘5 Audit (10e), ⌘6 People (10c), live only while it is the key window")
    func keys() {
        #expect(ServerKeyMap.places.map(\.symbols) == ["⌘1", "⌘2", "⌘3", "⌘4", "⌘5", "⌘6"])
        #expect(ServerKeyMap.places.map(\.label) == ["Server", "Devices", "Apps", "Activity", "Audit", "People"])
        #expect(ServerKeyMap.live(whenKey: true) == ServerKeyMap.places)
        #expect(ServerKeyMap.live(whenKey: false).isEmpty)
        #expect(ServerKeyMap.windowID == "server")
    }
}

/// A stderr tail holding `text`.
enum BoundedTailBox {
    static func tail(_ text: String) -> BoundedTail {
        var tail = BoundedTail()
        tail.append(Data(text.utf8))
        return tail
    }
}
