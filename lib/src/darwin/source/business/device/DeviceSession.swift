import BusinessJobs
import BusinessReads
import BusinessSession
import DataDiscovery
import DataProtocol
import Foundation
import InfrastructureProcess

/// A session on a paired server, with this Mac's files offered to it (GUI 7b;
/// the CLI's 60b): the relay between the server's session and this Mac's own
/// device child, `apogee __device-tools`, which runs each call under its own
/// gate in the granted folder.
///
/// It says what the server's session says, in order, but for the device's
/// own lines: a `tool_request` is relayed to the child (or refused), a
/// `tool_cancel` stops the call. The child's questions come back as this
/// Mac's cards (`DeviceMarks.onThisMac`), answered here and never by the
/// server; a read, which the child's gate never asks about, is asked by the
/// relay itself, since its file would leave for the server.
///
/// Offered only when the server's session announced device tools, it opened
/// in a folder, and the person granted that folder to that server -- asked
/// once (`grantRequests`), Allow or Not now. A call that arrives otherwise is
/// refused unrun. A Revoke stops the child at once, withdraws the offer, and
/// refuses every later call.
public actor DeviceSession: GrantAsking {
    public nonisolated let events: AsyncStream<SessionEvent>
    public nonisolated let grantRequests: AsyncStream<GrantRequest>
    private let continuation: AsyncStream<SessionEvent>.Continuation
    private let asks: AsyncStream<GrantRequest>.Continuation
    private let inner: any ChatSession
    private let server: DeviceServer
    private let folder: URL?
    private let book: DeviceGrantBook
    private let spawner: any ChildSpawner
    private let locateLocal: @Sendable () async -> DiscoveryOutcome
    private let home: URL
    private let apogeeHomes: [URL]
    private let registry: ChildRegistry?

    /// The server said it takes device tools.
    private var announced = false
    private var started = false
    /// The grant ask standing, with its refusal.
    private var asking: GrantRequest?
    private var child: (any RunningChild)?
    private var registration: ChildRegistry.Registration?
    private var watch: Int?
    private var declaration: DeviceDeclaration?
    private var revoked = false
    private var ended = false
    /// The calls handed to the child, awaiting its result.
    private var inFlight: [String: DeviceCall] = [:]
    /// The read the relay asks about now.
    private var askingRead: DeviceCall?
    /// The call whose question from the child stands now.
    private var childQuestion: String?
    /// The tools the person allowed on this Mac's card for the session.
    private var allowedForSession: Set<String> = []
    private var lastTurn: Int?

    public nonisolated var processIdentifier: Int32? { inner.processIdentifier }

    private init(
        inner: any ChatSession, server: DeviceServer, folder: URL?, book: DeviceGrantBook, spawner: any ChildSpawner,
        locateLocal: @escaping @Sendable () async -> DiscoveryOutcome, home: URL, apogeeHomes: [URL],
        registry: ChildRegistry?
    ) {
        (events, continuation) = AsyncStream.makeStream(of: SessionEvent.self)
        (grantRequests, asks) = AsyncStream.makeStream(of: GrantRequest.self)
        self.inner = inner
        self.server = server
        self.folder = folder
        self.book = book
        self.spawner = spawner
        self.locateLocal = locateLocal
        self.home = home
        self.apogeeHomes = apogeeHomes
        self.registry = registry
    }

    /// The relay over `inner`, reading it from now on.
    static func start(
        inner: any ChatSession, server: DeviceServer, folder: URL?, book: DeviceGrantBook, spawner: any ChildSpawner,
        locateLocal: @escaping @Sendable () async -> DiscoveryOutcome, home: URL, apogeeHomes: [URL],
        registry: ChildRegistry?
    ) -> DeviceSession {
        let session = DeviceSession(
            inner: inner, server: server, folder: folder, book: book, spawner: spawner, locateLocal: locateLocal,
            home: home, apogeeHomes: apogeeHomes, registry: registry)
        Task { await session.pump() }
        return session
    }

    /// The folder's name, the only word of its path the server is told.
    private var folderName: String { folder?.lastPathComponent ?? "" }

    // MARK: - The server's session

    private func pump() async {
        for await event in inner.events {
            guard case .event(let said) = event else {
                ended = true
                await endChild(withdraw: false)
                asks.finish()
                continuation.yield(event)
                continuation.finish()
                return
            }
            if let turn = said.turn { lastTurn = turn }
            if let call = DeviceCall(said) {
                await take(call)
                continue
            }
            if let cancel = DeviceCancel(said) {
                stop(cancel.callID)
                continue
            }
            continuation.yield(.event(marked(said)))
            if case .session(let info) = said.kind {
                await sessionSaid(info)
            }
        }
    }

    /// A `tool_status` naming one of this Mac's tools, marked for the window.
    private func marked(_ event: ProtocolEvent) -> ProtocolEvent {
        guard case .toolStatus(let text) = event.kind, text.contains("device__\(server.word)__") else { return event }
        var fields = event.fields
        fields[DeviceMarks.onThisMac] = .bool(true)
        return ProtocolEvent(kind: event.kind, fields: fields)
    }

    private func sessionSaid(_ info: SessionInfo) async {
        guard !started else { return }
        started = true
        announced = info.capabilities?.deviceTools ?? false
        guard announced, let folder else { return }
        if book.held(server: server.id, folder: folder.path) != nil {
            await offer()
            return
        }
        let ask = GrantRequest(
            serverID: server.id, serverName: server.name, folder: folder,
            refusal: GrantRule.refusal(folder: folder, home: home, apogeeHomes: apogeeHomes))
        asking = ask
        asks.yield(ask)
    }

    public func decideGrant(allow: Bool) async -> String? {
        guard let ask = asking else { return nil }
        asking = nil
        guard allow, !ended else { return nil }
        if let refusal = ask.refusal { return refusal }
        book.add(server: server.id, folder: ask.folder.path)
        await offer()
        return nil
    }

    // MARK: - The device child

    private func offer() async {
        guard let folder, child == nil, !revoked else { return }
        let found = await locateLocal()
        guard case .found(let binary, _) = found else {
            let hint = found.installHint ?? "Install Apogee on this Mac."
            say("This Mac offers no files to \(server.name): its own apogee was not found. \(hint)")
            return
        }
        let command = ChildCommand(
            executable: binary.url,
            arguments: Argv.line(["__device-tools"], options: [.value("--grant", folder.path), .value("--device", server.device)]),
            workingDirectory: folder)
        let running: any RunningChild
        do {
            running = try spawner.spawn(command)
        } catch {
            say("This Mac offers no files to \(server.name): its apogee could not be started (\(error))")
            return
        }
        child = running
        registration = registry?.register(
            kind: .job, label: ChildRegistry.label(for: ["__device-tools"]), processIdentifier: running.processIdentifier
        ) { [weak self] grace in await self?.stopChild(grace: grace) }
        if let grant = book.held(server: server.id, folder: folder.path) {
            watch = book.watch(grant.id) { [weak self] in Task { await self?.revoke() } }
        }
        Task { [weak self] in
            for await line in running.lines {
                await self?.childSaid(EventDecoder.decode(line: line))
            }
            let exit = await running.waitForExit()
            await self?.childEnded(running, exit: exit)
        }
    }

    private func childSaid(_ event: ProtocolEvent) async {
        guard !revoked, !ended else { return }
        if let declared = DeviceDeclaration(event) {
            declaration = declared
            try? await inner.sendDevice(.tools(grant: folderName, tools: declared.tools))
        } else if let progress = DeviceProgress(event), inFlight[progress.callID] != nil {
            try? await inner.sendDevice(.toolProgress(callID: progress.callID, text: progress.text))
        } else if let result = DeviceResult(event), inFlight.removeValue(forKey: result.callID) != nil {
            if childQuestion == result.callID { childQuestion = nil }
            try? await inner.sendDevice(.toolResult(callID: result.callID, content: result.content, isError: result.isError))
        } else if case .question(let question) = event.kind {
            childQuestion = question.callID
            var fields = event.fields
            fields[DeviceMarks.onThisMac] = .bool(true)
            if let turn = question.callID.flatMap({ inFlight[$0]?.turn }) ?? lastTurn { fields["turn"] = .number(Double(turn)) }
            continuation.yield(.event(ProtocolEvent(kind: event.kind, fields: fields)))
        }
    }

    private func childEnded(_ ended: any RunningChild, exit: ChildExit) async {
        guard child === ended else { return }
        registration?.leave()
        registration = nil
        child = nil
        let wasOffered = declaration != nil
        declaration = nil
        guard !revoked, !self.ended else { return }
        let words = ended.stderrTail.lastLine.map { ": \($0)" } ?? ""
        await failCalls("this Mac's apogee ended before it answered")
        if wasOffered { try? await inner.sendDevice(.tools(grant: folderName, tools: [])) }
        say("This Mac stopped offering \(folderName) to \(server.name)\(words)", closing: true)
    }

    /// Ends the child: its input closed, then signalled if it will not go.
    private func stopChild(grace: Duration) async {
        guard let running = child else { return }
        running.closeInput()
        let deadline = ContinuousClock.now + grace
        while child === running, ContinuousClock.now < deadline {
            try? await Task.sleep(for: .milliseconds(20))
        }
        guard child === running else { return }
        running.terminate()
        try? await Task.sleep(for: .seconds(2))
        if child === running { running.kill() }
    }

    private func endChild(withdraw: Bool) async {
        if let watch { book.unwatch(watch) }
        watch = nil
        await stopChild(grace: .seconds(2))
    }

    // MARK: - A device call

    private func take(_ call: DeviceCall) async {
        if revoked { return await refuse(call, "this Mac no longer offers \(folderName)") }
        guard let declaration, child != nil else { return await refuse(call, "this Mac offers no files to this session") }
        guard declaration.names.contains(call.name) else {
            return await refuse(call, "this Mac does not offer \(call.name)")
        }
        // The child's gate never asks about a read; its file would leave for
        // the server, so this Mac asks.
        if declaration.permission(of: call.name) == "read", !allowedForSession.contains(call.name) {
            askingRead = call
            continuation.yield(.event(readCard(call)))
            return
        }
        relay(call)
    }

    private func relay(_ call: DeviceCall) {
        guard let child else { return }
        inFlight[call.callID] = call
        do {
            try child.write(Data((DriverLine.toolRequest(callID: call.callID, name: call.name, arguments: call.arguments).encoded + "\n").utf8))
        } catch {
            inFlight[call.callID] = nil
            Task { await refuse(call, "this Mac's apogee is not taking calls") }
        }
    }

    private func refuse(_ call: DeviceCall, _ why: String) async {
        try? await inner.sendDevice(.toolResult(callID: call.callID, content: "Error: \(why)", isError: true))
    }

    /// The relay's own card for a read: the tool, its target, where the
    /// file goes -- and yes, session or no.
    private func readCard(_ call: DeviceCall) -> ProtocolEvent {
        let target = call.target ?? folderName
        var fields: [String: JSONValue] = [
            "type": .string("question"), "kind": .string("permission"), "tool": .string(call.name),
            "target": .string(target), "outbound": .bool(true), "tool_call_id": .string(call.callID),
            "detail": .string("what \(call.name) reads in \(folderName) goes to \(server.name)"),
            DeviceMarks.onThisMac: .bool(true),
            "questions": .array([
                .object([
                    "header": .string("Permission"), "question": .string("Allow \(call.name) on \(target)?"),
                    "multi_select": .bool(false),
                    "options": .array([
                        .object(["label": .string("yes"), "description": .string("Allow this once")]),
                        .object(["label": .string("session"), "description": .string("Allow for the rest of this session")]),
                        .object(["label": .string("no"), "description": .string("Deny")]),
                    ]),
                ])
            ]),
        ]
        if let turn = call.turn ?? lastTurn { fields["turn"] = .number(Double(turn)) }
        return EventDecoder.decode(line: JSONValue.object(fields).serialized)
    }

    /// The server cancelled the call's turn.
    private func stop(_ id: String) {
        if askingRead?.callID == id { askingRead = nil }
        if childQuestion == id { childQuestion = nil }
        guard inFlight[id] != nil, let child else { return }
        try? child.write(Data((DriverLine.toolCancel(callID: id).encoded + "\n").utf8))
    }

    private func failCalls(_ why: String) async {
        let calls = Array(inFlight.values) + (askingRead.map { [$0] } ?? [])
        inFlight = [:]
        askingRead = nil
        childQuestion = nil
        for call in calls { await refuse(call, why) }
    }

    // MARK: - Revoke

    /// The grant was revoked: the call in flight stopped, the child ended,
    /// the offer withdrawn, a standing card closed, every later call refused.
    func revoke() async {
        guard !revoked else { return }
        revoked = true
        watch = nil
        if let child {
            for id in inFlight.keys.sorted() {
                try? child.write(Data((DriverLine.toolCancel(callID: id).encoded + "\n").utf8))
            }
        }
        let offered = declaration != nil
        declaration = nil
        await failCalls("this Mac no longer offers \(folderName)")
        if offered { try? await inner.sendDevice(.tools(grant: folderName, tools: [])) }
        say("This Mac no longer offers \(folderName) to \(server.name).", closing: true)
        await stopChild(grace: .seconds(2))
    }

    // MARK: - Said in the window

    /// A notice of the relay's own, in the turn last seen; `closing` closes
    /// this Mac's cards still standing.
    private func say(_ text: String, closing: Bool = false) {
        var fields: [String: JSONValue] = ["type": .string("notice"), "text": .string(text)]
        if closing { fields[DeviceMarks.closesCards] = .bool(true) }
        if let lastTurn { fields["turn"] = .number(Double(lastTurn)) }
        continuation.yield(.event(EventDecoder.decode(line: JSONValue.object(fields).serialized)))
    }

    // MARK: - ChatSession

    public func send(user text: String) async throws -> Int { try await inner.send(user: text) }

    /// Answers the standing card: this Mac's -- the relay's read, or the
    /// device child's question -- or else the server's.
    public func answer(_ text: String) async throws {
        if let call = askingRead {
            askingRead = nil
            switch text {
            case "yes": relay(call)
            case "session", "always":
                allowedForSession.insert(call.name)
                relay(call)
            default:
                await refuse(call, "the user denied permission to run '\(call.name)' on this Mac. Do not retry it; continue without it or ask what to do instead.")
            }
            return
        }
        if childQuestion != nil, let child {
            childQuestion = nil
            // `always` is never offered on this Mac's card: the grant is the
            // standing consent, and the device's config is not written.
            let said = text == "always" ? "session" : text
            try? child.write(Data((DriverLine.answer(said).encoded + "\n").utf8))
            return
        }
        try await inner.answer(text)
    }

    public func attach(path: String, graph: String?) async throws { try await inner.attach(path: path, graph: graph) }
    public func detach(path: String) async throws { try await inner.detach(path: path) }
    public func set(_ settings: RunSettings) async throws { try await inner.set(settings) }
    public func compact() async throws { try await inner.compact() }
    public func cancel() async throws { try await inner.cancel() }
    public func close() async { await inner.close() }

    public func stop(grace: Duration) async {
        await inner.stop(grace: grace)
        await endChild(withdraw: false)
    }

    public func terminateNow() async {
        await inner.terminateNow()
        child?.terminate()
    }

    public func sendDevice(_ line: DriverLine) async throws { try await inner.sendDevice(line) }
}
