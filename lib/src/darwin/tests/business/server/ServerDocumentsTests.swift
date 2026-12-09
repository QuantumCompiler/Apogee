import BusinessReads
import DataProtocol
import Foundation
import InfrastructureProcess
import Testing

@testable import BusinessServer

/// The window's documents, read as the binary prints them (GUI 10b): each
/// recorded from the build-tree binary by `scripts/refresh-server-fixtures.sh`.
@Suite("The server window's documents")
struct ServerDocumentsTests {
    @Test("a home that never served: not running, no server, nothing to show")
    func none() {
        let status = ServeStatus(document: document("serve-status-none.json"))
        #expect(!status.running)
        #expect(status.servers.isEmpty && status.server == nil)
    }

    @Test("a running server: its address, flags, backends and live counts, typed; its record kept whole")
    func running() throws {
        let status = ServeStatus(document: document("serve-status-running.json"))
        let server = try #require(status.server)
        #expect(status.running && server.isRunning)
        #expect(server.url.hasPrefix("http://127.0.0.1:") && server.loopback && !server.tls)
        #expect(server.port == Int(server.url.split(separator: ":").last ?? ""))
        #expect(!server.allowRemote && !server.devicesOnly && !server.tools)
        #expect(server.version == "0.2.4" && !server.started.isEmpty)
        #expect(server.managedBy == nil, "started at a prompt")
        #expect(server.backends == [.init(name: "actor", isDefault: true, state: "nothing_to_load")])
        #expect(server.live?.open == 1, "the read itself")
        #expect(server.drift == [], "serving what the file says")
        #expect(server.value["record"]?["flags"]?["max_sessions"]?.intValue == 16, "unknown fields kept")
    }

    @Test("a change the file holds that the server doesn't serve: the drift, with the CLI's why")
    func drift() throws {
        let server = try #require(ServeStatus(document: document("serve-status-drift.json")).server)
        let drift = try #require(server.drift(of: "serve.session_ttl"))
        #expect(drift.onDisk == "5" && drift.served == "60" && drift.status == "restart")
        #expect(drift.why?.contains("stop and start serve") == true)
        #expect(server.lastReload?.needsRestart == ["serve.session_ttl"])
    }

    @Test("a server that died without removing its record: stale, its problem in the CLI's words, what is owed unknown")
    func stale() throws {
        let status = ServeStatus(document: document("serve-status-stale.json"))
        let server = try #require(status.server)
        #expect(!status.running && server.state == "stale" && !server.isRunning)
        #expect(server.problem?.contains("did not stop cleanly") == true)
        #expect(server.live == nil && server.drift == nil)
        #expect(server.backends.map(\.name) == ["actor"], "named by the record when none answered")
    }

    @Test("the service: absent as recorded, installed and running as hand-made from the CLI's document")
    func service() {
        let absent = ServeService(document: document("serve-service-absent.json"))
        #expect(absent.supported && !absent.installed && !absent.running && absent.pid == nil)
        #expect(absent.label == "com.quantumcompiler.apogee.serve")
        #expect(absent.starts.contains("at login"))
        let running = ServeService(document: document("serve-service-running-handmade.json"))
        #expect(running.installed && running.running && running.pid == 4127 && running.problems.isEmpty)
    }

    @Test("how clients connect: every key typed, its source said, the file's own keys known")
    func settings() {
        let defaults = ServeSettings(document: document("config-get-serve-defaults.json"))
        #expect(defaults.value(.bind) == "127.0.0.1" && defaults.value(.port) == "8080")
        #expect(defaults.value(.tls) == "auto" && defaults.value(.tools) == "false" && defaults.value(.sessionTTL) == "60")
        #expect(!defaults.hasSection && !defaults.isSet(.port))
        let set = ServeSettings(document: document("config-get-serve-set.json"))
        #expect(set.value(.sessionTTL) == "5" && set.isSet(.sessionTTL) && set.hasSection)
    }

    @Test("a reload: what it applied, owed and held, in one line")
    func reload() throws {
        let reload = try #require(ReloadResult(value: document("serve-reload.json").value))
        #expect(reload.line == "Reloaded: nothing changed")
        let owed = ReloadResult(at: "", applied: ["models.default"], needsRestart: ["serve.port"], heldByFlag: [], refused: nil)
        #expect(owed.line == "Reloaded: applied models.default; needs a restart for serve.port")
        #expect(ReloadResult(value: .null) == nil)
    }

    @Test("every argv is the verb a person types; a value goes after the end of options")
    func verbs() {
        #expect(ServerVerbs.status == ["serve", "status"])
        #expect(ServerVerbs.set(.port, to: "9000") == ["config", "set", "--", "serve.port", "9000"])
        #expect(ServerVerbs.set(.bind, to: "-x") == ["config", "set", "--", "serve.bind", "-x"])
        #expect(ServerVerbs.verbs(of: "serve") == ["__complete", "serve", ""])
    }
}

@Suite("Whether this Mac serves", .timeLimit(.minutes(1)))
struct ServerOfferTests {
    func reader(_ runner: ScriptedRunner) -> ServerReader { ServerReader(runner: runner, binary: localBinary) }

    @Test("a fresh home, no service, no serve section: not offered, after the three local reads")
    func doesNotServe() async {
        let runner = ScriptedRunner()
        runner.reading(ServerVerbs.status, fixture("serve-status-none.json"))
        runner.reading(ServerVerbs.service, fixture("serve-service-absent.json"))
        runner.reading(ServerVerbs.settings, fixture("config-get-serve-defaults.json"))
        let offer = await ServerOffer.read(reader(runner))
        #expect(!offer.serves)
        #expect(runner.ran == [ServerVerbs.status, ServerVerbs.service, ServerVerbs.settings])
    }

    @Test("a server running, or its record left: offered on the status read alone")
    func runs() async {
        for name in ["serve-status-running.json", "serve-status-stale.json"] {
            let runner = ScriptedRunner()
            runner.reading(ServerVerbs.status, fixture(name))
            let offer = await ServerOffer.read(reader(runner))
            #expect(offer.serves, "\(name)")
            #expect(runner.ran == [ServerVerbs.status])
        }
    }

    @Test("a service installed, or a serve section of the person's own: offered")
    func optedIn() async {
        let installed = ScriptedRunner()
        installed.reading(ServerVerbs.status, fixture("serve-status-none.json"))
        installed.reading(ServerVerbs.service, fixture("serve-service-stopped-handmade.json"))
        #expect(await ServerOffer.read(reader(installed)).serves)
        let configured = ScriptedRunner()
        configured.reading(ServerVerbs.status, fixture("serve-status-none.json"))
        configured.reading(ServerVerbs.service, fixture("serve-service-absent.json"))
        configured.reading(ServerVerbs.settings, fixture("config-get-serve-set.json"))
        #expect(await ServerOffer.read(reader(configured)).serves)
    }

    @Test("an older apogee's refusal (0.2.0's 109): no offer, nothing read after it, kept as older -- never a failure")
    func older() async {
        let runner = ScriptedRunner()
        runner.refusing(ServerVerbs.status, exit: 109, stderr: fixture("older-refusal-handmade.err"))
        let offer = await ServerOffer.read(reader(runner))
        #expect(!offer.serves && offer.status == .older)
        #expect(runner.ran == [ServerVerbs.status])
        let other = ScriptedRunner()
        other.refusing(ServerVerbs.status, exit: 1, stderr: "apogee: servers/ is unreadable\n")
        #expect(await ServerOffer.read(reader(other)).status == .failed("apogee: servers/ is unreadable (exited with status 1)"))
    }

    @Test("the verbs the binary offers, from its completion: serve's four, flags dropped")
    func verbsOffered() async {
        let runner = ScriptedRunner()
        runner.answering(ServerVerbs.verbs(of: "serve"), .done(stdout: fixture("complete-serve.txt") + "--help\n"))
        #expect(await reader(runner).verbs(of: "serve") == ["status", "reload", "activity", "service"])
        let none = ScriptedRunner()
        none.answering(ServerVerbs.verbs(of: "serve"), .failed(exit: .init(reason: .exited, status: 1), stderrTail: .init()))
        #expect(await reader(none).verbs(of: "serve") == [])
    }
}
