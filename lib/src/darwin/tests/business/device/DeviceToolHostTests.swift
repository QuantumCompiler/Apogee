import BusinessDevice
import BusinessJobs
import BusinessSession
import DataDiscovery
import DataPreferences
import DataProtocol
import Foundation
import InfrastructureProcess
import Testing

/// One host over a sandbox: a served session the test speaks for, device
/// children the test plays, the grants in memory.
private struct Rig {
    let sandbox: Sandbox
    let chat = ServerChat()
    let spawner: DeviceSpawner
    let book: DeviceGrantBook
    let registry = ChildRegistry()
    let host: DeviceToolHost
    static let studio = DeviceServer(id: "S1", name: "studio.local", device: "laptop")
    static let localBinary = URL(fileURLWithPath: "/opt/apogee/apogee-dev")

    init(found: Bool = true, deviceStderr: String = "") throws {
        sandbox = try Sandbox()
        spawner = DeviceSpawner(stderr: deviceStderr)
        book = DeviceGrantBook(preferences: Preferences(store: MemoryStore()))
        let outcome: DiscoveryOutcome =
            found
            ? .found(FoundBinary(url: Self.localBinary, source: .dev, version: "0.2.4", versionLine: "apogee 0.2.4"), skipped: [])
            : .notFound(skipped: [], channel: .dev)
        host = DeviceToolHost(
            base: ServerStarter(chat: chat), book: book, spawner: spawner,
            server: { url in url.scheme == "apogee-server" ? Self.studio : nil }, locateLocal: { outcome },
            home: sandbox.home, apogeeHomes: sandbox.apogeeHomes, registry: registry)
    }

    /// A session on the server, in `folder`.
    func open(in folder: URL?) -> any ChatSession {
        var launch = ChatLaunch()
        launch.folder = folder
        return host.openChat(binary: URL(string: "apogee-server://S1")!, launch: launch)
    }
}

/// Collects what a session says, as the window would.
private final class Heard: @unchecked Sendable {
    private let events = MutexBox<[ProtocolEvent]>([])
    private let asks = MutexBox<[GrantRequest]>([])

    init(_ session: any ChatSession) {
        Task { for await event in session.events { if case .event(let e) = event { events.append(e) } } }
        if let asking = session as? any GrantAsking {
            Task { for await ask in asking.grantRequests { asks.append(ask) } }
        }
    }

    var all: [ProtocolEvent] { events.value }
    var grantAsks: [GrantRequest] { asks.value }
    var cards: [ProtocolEvent] { all.filter { $0.type == "question" } }
    var notices: [String] { all.compactMap { if case .notice(let text) = $0.kind { text } else { nil } } }
}

@Suite("The device tool host (GUI 7b)")
struct DeviceToolHostTests {
    @Test("a local session is handed on as it was: never wrapped, never offered")
    func local() throws {
        let rig = try Rig()
        let session = rig.host.openChat(binary: URL(fileURLWithPath: "/usr/local/bin/apogee"), launch: ChatLaunch(folder: rig.sandbox.project))
        #expect(session as AnyObject === rig.chat)
        #expect(rig.spawner.commands.isEmpty)
    }

    @Test("a server that never announced device tools: no ask, no offer, and a stray call is refused unrun")
    func notAnnounced() async throws {
        let rig = try Rig()
        _ = rig.book.add(server: "S1", folder: rig.sandbox.project.path)
        let session = rig.open(in: rig.sandbox.project)
        let heard = Heard(session)
        rig.chat.announce(deviceTools: false)
        rig.chat.request("dt-1", "read_file", #"{"path":"a.txt"}"#)
        #expect(await eventually { rig.chat.device.count == 1 })
        #expect(rig.chat.device == [#"{"type":"tool_result","call_id":"dt-1","content":"Error: this Mac offers no files to this session","is_error":true}"#])
        #expect(rig.spawner.commands.isEmpty)
        #expect(heard.grantAsks.isEmpty)
        #expect(!heard.all.contains { $0.type == "tool_request" })
    }

    @Test("a server session opened in no folder offers nothing and refuses a stray call")
    func noFolder() async throws {
        let rig = try Rig()
        let session = rig.open(in: nil)
        let heard = Heard(session)
        rig.chat.announce(deviceTools: true)
        rig.chat.request("dt-1", "read_file", #"{"path":"a.txt"}"#)
        #expect(await eventually { rig.chat.device.count == 1 })
        #expect(rig.chat.device.first?.contains(#""is_error":true"#) == true)
        #expect(heard.grantAsks.isEmpty && rig.spawner.commands.isEmpty)
    }

    @Test("no grant held: the person is asked once; Not now offers nothing and a stray call is refused")
    func notNow() async throws {
        let rig = try Rig()
        let session = rig.open(in: rig.sandbox.project)
        let heard = Heard(session)
        rig.chat.announce(deviceTools: true)
        #expect(await eventually { heard.grantAsks.count == 1 })
        let ask = try #require(heard.grantAsks.first)
        #expect(ask.serverName == "studio.local" && ask.folder == rig.sandbox.project && ask.refusal == nil)
        #expect(ask.question == "Let studio.local work in project on this Mac?")
        let asking = try #require(session as? any GrantAsking)
        #expect(await asking.decideGrant(allow: false) == nil)
        #expect(rig.book.grants.isEmpty)
        rig.chat.request("dt-1", "read_file", #"{"path":"a.txt"}"#)
        #expect(await eventually { rig.chat.device.count == 1 })
        #expect(rig.spawner.commands.isEmpty)
    }

    @Test("Allow keeps the grant and offers the folder through this Mac's own apogee, by its name alone")
    func allow() async throws {
        let rig = try Rig()
        let session = rig.open(in: rig.sandbox.project)
        let heard = Heard(session)
        rig.chat.announce(deviceTools: true)
        #expect(await eventually { heard.grantAsks.count == 1 })
        let asking = try #require(session as? any GrantAsking)
        #expect(await asking.decideGrant(allow: true) == nil)
        #expect(rig.book.held(server: "S1", folder: rig.sandbox.project.path) != nil)
        #expect(await eventually { rig.spawner.commands.count == 1 })
        let command = try #require(rig.spawner.commands.first)
        #expect(command.executable == Rig.localBinary)
        #expect(command.arguments == ["__device-tools", "--grant", rig.sandbox.project.path, "--device", "laptop"])
        #expect(command.workingDirectory == rig.sandbox.project)
        #expect(rig.registry.children(.job).map(\.label) == ["apogee __device-tools"])
        let device = try #require(rig.spawner.children.first)
        device.say(try deviceChildLines()[0])
        #expect(await eventually { rig.chat.device.count == 1 })
        let offer = try #require(rig.chat.device.first)
        #expect(offer.hasPrefix(#"{"type":"tools","grant":"project","tools":[{"#))
        // The grant is named by the folder's name; the definitions are the
        // CLI's own words, as the child wrote them.
        #expect(!offer.contains(#""grant":"/"#))
    }

    @Test("a granted session: a write asked on this Mac's card, answered there, run by the device child, its result sent back")
    func write() async throws {
        let rig = try Rig()
        _ = rig.book.add(server: "S1", folder: rig.sandbox.project.path)
        let session = rig.open(in: rig.sandbox.project)
        let heard = Heard(session)
        let lines = try deviceChildLines()
        rig.chat.announce(deviceTools: true)
        #expect(await eventually { rig.spawner.children.count == 1 })
        #expect(heard.grantAsks.isEmpty)
        let device = try #require(rig.spawner.children.first)
        device.say(lines[0])
        #expect(await eventually { rig.chat.device.count == 1 })

        rig.chat.request("dt-2", "write_file", #"{"path":"notes.md","content":"- buy milk\n- call home\n"}"#, turn: 3)
        #expect(await eventually { device.written.count == 1 })
        #expect(device.written[0] == #"{"type":"tool_request","call_id":"dt-2","name":"write_file","arguments":{"content":"- buy milk\n- call home\n","path":"notes.md"}}"#)
        // The child's own question, on this Mac's card, in the call's turn.
        device.say(lines[3])
        #expect(await eventually { heard.cards.count == 1 })
        let card = try #require(heard.cards.first)
        #expect(DeviceMarks.marked(card, DeviceMarks.onThisMac))
        #expect(card.turn == 3)
        guard case .question(let question) = card.kind else { Issue.record("not a question"); return }
        #expect(question.tool == "write_file" && question.callID == "dt-2")
        try await session.answer("yes")
        #expect(await eventually { device.written.count == 2 })
        #expect(device.written[1] == #"{"type":"answer","text":"yes"}"#)
        #expect(!rig.chat.calls.contains { $0.hasPrefix("answer:") }, "the server is never answered for this Mac's card")
        device.say(lines[4])
        device.say(lines[5])
        #expect(await eventually { rig.chat.device.count == 3 })
        #expect(rig.chat.device[1] == #"{"type":"tool_progress","call_id":"dt-2","text":"[tool] write_file"}"#)
        #expect(rig.chat.device[2] == #"{"type":"tool_result","call_id":"dt-2","content":"Wrote 23 bytes to /Users/me/project/notes.md","is_error":false}"#)
    }

    @Test("a denial on the child's card reaches the server as the tool result the model reads")
    func deniedCommand() async throws {
        let rig = try Rig()
        _ = rig.book.add(server: "S1", folder: rig.sandbox.project.path)
        let session = rig.open(in: rig.sandbox.project)
        let heard = Heard(session)
        let lines = try deviceChildLines()
        rig.chat.announce(deviceTools: true)
        #expect(await eventually { rig.spawner.children.count == 1 })
        let device = try #require(rig.spawner.children.first)
        device.say(lines[0])
        #expect(await eventually { rig.chat.device.count == 1 })
        rig.chat.request("dt-3", "run_command", #"{"command":"echo hi"}"#)
        #expect(await eventually { device.written.count == 1 })
        device.say(lines[6])
        #expect(await eventually { heard.cards.count == 1 })
        try await session.answer("no")
        #expect(await eventually { device.written.last == #"{"type":"answer","text":"no"}"# })
        device.say(lines[7])
        #expect(await eventually { rig.chat.device.last?.contains(#""call_id":"dt-3""#) == true })
        #expect(rig.chat.device.last?.contains("the user denied permission") == true)
        #expect(rig.chat.device.last?.contains(#""is_error":true"#) == true)
    }

    @Test("a read is asked too -- its file would leave for the server -- on this Mac's card: no denies it unrun, session allows the tool from then on")
    func reads() async throws {
        let rig = try Rig()
        _ = rig.book.add(server: "S1", folder: rig.sandbox.project.path)
        let session = rig.open(in: rig.sandbox.project)
        let heard = Heard(session)
        rig.chat.announce(deviceTools: true)
        #expect(await eventually { rig.spawner.children.count == 1 })
        let device = try #require(rig.spawner.children.first)
        device.say(try deviceChildLines()[0])
        #expect(await eventually { rig.chat.device.count == 1 })

        rig.chat.request("dt-1", "read_file", #"{"path":"notes.md"}"#)
        #expect(await eventually { heard.cards.count == 1 })
        let card = try #require(heard.cards.first)
        #expect(DeviceMarks.marked(card, DeviceMarks.onThisMac))
        guard case .question(let question) = card.kind else { Issue.record("not a question"); return }
        #expect(question.isPermission && question.tool == "read_file" && question.target == "notes.md")
        #expect(question.outbound && question.detail?.contains("studio.local") == true)
        #expect(question.items.first?.options.map(\.label) == ["yes", "session", "no"])
        try await session.answer("no")
        #expect(await eventually { rig.chat.device.count == 2 })
        #expect(rig.chat.device[1].contains(#""call_id":"dt-1""#) && rig.chat.device[1].contains("denied"))
        #expect(device.written.isEmpty, "a denied read never reaches the child")

        rig.chat.request("dt-2", "read_file", #"{"path":"notes.md"}"#)
        #expect(await eventually { heard.cards.count == 2 })
        try await session.answer("session")
        #expect(await eventually { device.written.count == 1 })
        rig.chat.request("dt-3", "read_file", #"{"path":"other.md"}"#)
        #expect(await eventually { device.written.count == 2 })
        #expect(heard.cards.count == 2, "allowed for the session: asked no more")
    }

    @Test("a folder that can never be granted is refused, and says why")
    func refusedFolder() async throws {
        let rig = try Rig()
        let session = rig.open(in: rig.sandbox.home)
        let heard = Heard(session)
        rig.chat.announce(deviceTools: true)
        #expect(await eventually { heard.grantAsks.count == 1 })
        #expect(heard.grantAsks.first?.refusal?.contains("home folder") == true)
        let asking = try #require(session as? any GrantAsking)
        let refusal = await asking.decideGrant(allow: true)
        #expect(refusal?.contains("home folder") == true)
        #expect(rig.book.grants.isEmpty && rig.spawner.commands.isEmpty)
    }

    @Test("no local apogee: nothing offered, and the session says why, naming the install line")
    func noLocalBinary() async throws {
        let rig = try Rig(found: false)
        _ = rig.book.add(server: "S1", folder: rig.sandbox.project.path)
        let session = rig.open(in: rig.sandbox.project)
        let heard = Heard(session)
        rig.chat.announce(deviceTools: true)
        #expect(await eventually { !heard.notices.isEmpty })
        #expect(heard.notices.first?.contains(InstallChannel.dev.installHint) == true)
        #expect(rig.spawner.commands.isEmpty)
    }

    @Test("Revoke takes effect at once: the call stopped, the child ended, the offer withdrawn, a standing card closed, the next call refused in one line")
    func revoke() async throws {
        let rig = try Rig()
        let grant = rig.book.add(server: "S1", folder: rig.sandbox.project.path)
        let session = rig.open(in: rig.sandbox.project)
        let heard = Heard(session)
        let lines = try deviceChildLines()
        rig.chat.announce(deviceTools: true)
        #expect(await eventually { rig.spawner.children.count == 1 })
        let device = try #require(rig.spawner.children.first)
        device.say(lines[0])
        #expect(await eventually { rig.chat.device.count == 1 })
        rig.chat.request("dt-2", "write_file", #"{"path":"notes.md","content":"x"}"#)
        #expect(await eventually { device.written.count == 1 })
        device.say(lines[3])
        #expect(await eventually { heard.cards.count == 1 })

        rig.book.revoke(grant.id)
        #expect(await eventually { device.exited })
        #expect(device.written.contains(#"{"type":"tool_cancel","call_id":"dt-2"}"#))
        #expect(await eventually { rig.chat.device.contains(#"{"type":"tools","grant":"project","tools":[]}"#) })
        #expect(rig.chat.device.contains { $0.contains(#""call_id":"dt-2""#) && $0.contains("this Mac no longer offers project") })
        #expect(await eventually { heard.all.contains { DeviceMarks.marked($0, DeviceMarks.closesCards) } })
        #expect(rig.registry.children(.job).isEmpty)

        rig.chat.request("dt-4", "read_file", #"{"path":"notes.md"}"#)
        #expect(await eventually { rig.chat.device.last?.contains(#""call_id":"dt-4""#) == true })
        #expect(rig.chat.device.last == #"{"type":"tool_result","call_id":"dt-4","content":"Error: this Mac no longer offers project","is_error":true}"#)
        #expect(rig.spawner.children.count == 1, "nothing is started again")
    }

    @Test("the session's end ends its device child")
    func sessionEnds() async throws {
        let rig = try Rig()
        _ = rig.book.add(server: "S1", folder: rig.sandbox.project.path)
        let session = rig.open(in: rig.sandbox.project)
        _ = Heard(session)
        rig.chat.announce(deviceTools: true)
        #expect(await eventually { rig.spawner.children.count == 1 })
        let device = try #require(rig.spawner.children.first)
        rig.chat.end()
        #expect(await eventually { device.exited })
        #expect(device.inputClosed)
    }

    @Test("this Mac's device calls are marked in the transcript's lines; another device's are not")
    func marked() async throws {
        let rig = try Rig()
        _ = rig.book.add(server: "S1", folder: rig.sandbox.project.path)
        let session = rig.open(in: rig.sandbox.project)
        let heard = Heard(session)
        rig.chat.announce(deviceTools: true)
        #expect(await eventually { rig.spawner.children.count == 1 })
        rig.chat.emit(#"{"type":"tool_status","text":"[tool] device__laptop__read_file","turn":1}"#)
        rig.chat.emit(#"{"type":"tool_status","text":"[tool] device__phone__read_file","turn":1}"#)
        #expect(await eventually { heard.all.filter { $0.type == "tool_status" }.count == 2 })
        let statuses = heard.all.filter { $0.type == "tool_status" }
        #expect(DeviceMarks.marked(statuses[0], DeviceMarks.onThisMac))
        #expect(!DeviceMarks.marked(statuses[1], DeviceMarks.onThisMac))
    }
}

/// A value behind a lock, for a collector's tasks.
final class MutexBox<Value: Sendable>: @unchecked Sendable {
    private let lock = NSLock()
    private var stored: Value
    init(_ value: Value) { stored = value }
    var value: Value { lock.withLock { stored } }
    func append<Element>(_ element: Element) where Value == [Element] { lock.withLock { stored.append(element) } }
}
