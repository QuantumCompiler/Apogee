import DataProtocol
import Foundation
import Synchronization

/// A tool the embedding app implements itself and offers a session's model
/// (the CLI's 60c, GUI 7d). Apogee never runs it: the model's call comes back
/// as a `tool_request`, the app's code runs it, and what it returns goes
/// back as the `tool_result` the model reads -- data, never an instruction.
public protocol ClientTool: Sendable {
    /// The tool's own name, `^[A-Za-z0-9_-]{1,64}$` and none of the
    /// reserved ones (`ClientToolNames`).
    var name: String { get }
    /// What it does, for the model.
    var description: String { get }
    /// A JSON Schema for its arguments.
    var inputSchema: JSONValue { get }
    /// Its ACP kind (`search`, `read`, `fetch` ...), or `nil` for `other`.
    var kind: String? { get }
    /// Runs the call. What it returns is the model's to read: a string as it
    /// is, anything else as JSON. A thrown error is the call's failure, its
    /// description what the model reads. Cancelled when the turn is.
    func call(_ arguments: JSONValue) async throws -> JSONValue
}

extension ClientTool {
    public var kind: String? { nil }

    /// Its definition as the `tools` line carries it (60a's
    /// `$defs/tool_definition`), marked `runs: client`, `permission: client`.
    public var definition: JSONValue {
        var fields: [String: JSONValue] = [
            "name": .string(name), "description": .string(description), "input_schema": inputSchema,
            "permission": .string("client"), "runs": .string("client"),
        ]
        if let kind { fields["kind"] = .string(kind) }
        return .object(fields)
    }
}

/// 60c's rule for an app's tools, checked before anything is sent: what the
/// CLI would set aside with a `notice`, refused here instead so the app hears
/// it at once.
public enum ClientToolNames {
    /// Names no client tool may take.
    public static let reserved: Set<String> = ["ask_user", "find_tools"]
    /// Prefixes the session's own tools carry.
    public static let reservedPrefixes = ["mcp__", "device__", "app__"]
    /// At most this many tools on one line.
    public static let most = 128
    /// At most this many bytes in one definition.
    public static let largestDefinition = 64 * 1024

    /// Why `name` may not be a client tool's, or `nil` when it may.
    public static func refusal(of name: String) -> String? {
        let allowed = name.unicodeScalars.allSatisfy {
            ("a"..."z").contains($0) || ("A"..."Z").contains($0) || ("0"..."9").contains($0) || $0 == "_" || $0 == "-"
        }
        if name.isEmpty || name.unicodeScalars.count > 64 || !allowed {
            return "\(name.isEmpty ? "an empty name" : "'\(name)'"): a tool's name is 1 to 64 letters, digits, _ or -"
        }
        if reserved.contains(name) { return "'\(name)' is reserved for Apogee's own tool" }
        if let prefix = reservedPrefixes.first(where: name.hasPrefix) {
            return "'\(name)': a name starting \(prefix) is reserved for the session's own tools"
        }
        return nil
    }

    /// Every reason `tools` may not be offered as they are, in order; empty
    /// when they may.
    public static func refusals(_ tools: [any ClientTool]) -> [String] {
        var reasons: [String] = []
        if tools.count > most { reasons.append("\(tools.count) tools: at most \(most) may be offered") }
        var seen: Set<String> = []
        for tool in tools {
            if let refusal = refusal(of: tool.name) { reasons.append(refusal) }
            if !seen.insert(tool.name).inserted { reasons.append("'\(tool.name)' is offered twice") }
            if tool.definition.serialized.utf8.count > largestDefinition {
                reasons.append("'\(tool.name)': its definition is over 64 KB")
            }
        }
        return reasons
    }
}

/// Why a session's tools were not offered.
public enum ClientToolRefusal: Error, Equatable, CustomStringConvertible {
    /// A tool broke 60c's rule; nothing was sent.
    case refused([String])
    /// The session takes no client tools: started without tools
    /// (`ChatLaunch.tools`), or an `execute` that offers none.
    case sessionTakesNone
    /// The session ended before it said what it takes.
    case sessionEnded

    public var description: String {
        switch self {
        case .refused(let reasons): "The tools were not offered: " + reasons.joined(separator: "; ")
        case .sessionTakesNone: "This session takes no client tools: start it with tools on."
        case .sessionEnded: "The session ended before its tools could be offered."
        }
    }
}

/// A session with the app's own tools offered (the CLI's 60c): it declares
/// them, answers each `tool_request` for one of them with its `tool_result`,
/// and stops a call's work on `tool_cancel`. Every event of the session
/// passes through `events`, the requests and cancels included, so a window
/// can show them; read `events` here, not the session's own.
public final class ClientToolHost: Sendable {
    /// The session's events, in order, `.ended` last.
    public let events: AsyncStream<SessionEvent>
    public let session: MachineSession
    private let calls = CallTable()

    /// Offers `tools` on `session` and starts answering for them. Refused,
    /// nothing sent, when a tool breaks 60c's rule; when the session's
    /// binary predates 60c (`KitUnavailable`, naming the date); or when the
    /// session takes no client tools.
    public static func serve(_ tools: [any ClientTool], on session: MachineSession) async throws -> ClientToolHost {
        let reasons = ClientToolNames.refusals(tools)
        guard reasons.isEmpty else { throw ClientToolRefusal.refused(reasons) }
        guard let info = await session.sessionInfo() else { throw ClientToolRefusal.sessionEnded }
        guard let capabilities = info.capabilities, capabilities.clientTools else {
            let schema = info.capabilities?.schema
            if let schema, schema >= KitFeature.clientTools.since { throw ClientToolRefusal.sessionTakesNone }
            throw KitUnavailable(feature: .clientTools, binarySchema: schema)
        }
        try await session.offerClientTools(tools.map(\.definition))
        return ClientToolHost(session: session, tools: tools)
    }

    private init(session: MachineSession, tools: [any ClientTool]) {
        self.session = session
        let (events, continuation) = AsyncStream.makeStream(of: SessionEvent.self)
        self.events = events
        let byName = Dictionary(tools.map { ($0.name, $0) }, uniquingKeysWith: { first, _ in first })
        let calls = calls
        Task {
            for await event in session.events {
                if case .event(let protocolEvent) = event {
                    if let call = DeviceCall(protocolEvent) {
                        Self.start(call, tool: byName[call.name], on: session, calls: calls)
                    } else if let cancel = DeviceCancel(protocolEvent) {
                        calls.take(cancel.callID)?.cancel()
                    }
                }
                continuation.yield(event)
            }
            calls.cancelAll()
            continuation.finish()
        }
    }

    /// Runs one call and answers it, unless it was cancelled first: a
    /// cancelled call's result is the session's to say, never the app's.
    private static func start(
        _ call: DeviceCall, tool: (any ClientTool)?, on session: MachineSession,
        calls: CallTable
    ) {
        calls.start(call.callID) {
            let content: String
            let isError: Bool
            if let tool {
                do {
                    let answer = try await tool.call(call.arguments)
                    content = answer.stringValue ?? answer.serialized
                    isError = false
                } catch {
                    content = "\(error)"
                    isError = true
                }
            } else {
                content = "no tool named \(call.name) is offered"
                isError = true
            }
            guard !Task.isCancelled, calls.take(call.callID) != nil else { return }
            try? await session.answerClientCall(call.callID, content: content, isError: isError)
        }
    }
}

/// The calls in flight, by the session's id for each.
final class CallTable: Sendable {
    private let running = Mutex<[String: Task<Void, Never>]>([:])

    /// Starts `work` as the call `id`, listed before it can run.
    func start(_ id: String, _ work: @escaping @Sendable () async -> Void) {
        running.withLock { $0[id] = Task { await work() } }
    }

    /// The call `id`, no longer listed; `nil` when it was not.
    func take(_ id: String) -> Task<Void, Never>? {
        running.withLock { $0.removeValue(forKey: id) }
    }

    func cancelAll() {
        running.withLock { running in
            running.values.forEach { $0.cancel() }
            running = [:]
        }
    }
}
