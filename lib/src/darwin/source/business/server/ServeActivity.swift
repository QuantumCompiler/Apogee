import DataProtocol
import Foundation

/// One credential's row of `serve activity` (the CLI's 62e): who it is, from
/// where, whether it is connected, what it has in flight, its live sessions,
/// its requests by outcome, its use per backend and its tools by name.
/// Metadata only -- the CLI's row has no field for a message, an answer, a
/// title or a tool's arguments, and neither has this.
public struct ActivityRow: Sendable, Equatable, Identifiable {
    /// A request in flight: its route pattern, backend, state and when it began.
    public struct Call: Sendable, Equatable {
        public let method: String
        public let route: String
        public let backend: String?
        /// `running`, `queued` (with its `place`), `attached` or `waiting`; a later word kept.
        public let state: String
        public let place: Int?
        public let started: String

        public init(method: String, route: String, backend: String?, state: String, place: Int? = nil, started: String) {
            self.method = method
            self.route = route
            self.backend = backend
            self.state = state
            self.place = place
            self.started = started
        }

        init(value: JSONValue) {
            self.init(
                method: value["method"]?.stringValue ?? "", route: value["route"]?.stringValue ?? "",
                backend: value["backend"]?.stringValue, state: value["state"]?.stringValue ?? "",
                place: value["place"]?.intValue, started: value["started"]?.stringValue ?? "")
        }
    }

    /// A live server-side session the credential minted: never its id's
    /// content, only its backend, turns and state.
    public struct Session: Sendable, Equatable {
        public let backend: String
        public let turns: Int
        /// `running` or `idle`.
        public let state: String

        public init(backend: String, turns: Int, state: String) {
            self.backend = backend
            self.turns = turns
            self.state = state
        }
    }

    /// Requests by outcome.
    public struct Requests: Sendable, Equatable {
        public let ok: Int
        public let refused: Int
        public let failed: Int
        public let cancelled: Int

        public init(ok: Int, refused: Int, failed: Int, cancelled: Int) {
            self.ok = ok
            self.refused = refused
            self.failed = failed
            self.cancelled = cancelled
        }
    }

    /// Use of one backend: the tokens it reported, and the server's estimate
    /// where it reported none -- kept apart, as the CLI keeps them.
    public struct BackendUse: Sendable, Equatable {
        public let name: String
        public let requests: Int
        public let promptTokens: Int
        public let completionTokens: Int
        public let estimatedPromptTokens: Int
        public let estimatedCompletionTokens: Int

        init(value: JSONValue) {
            name = value["name"]?.stringValue ?? ""
            requests = value["requests"]?.intValue ?? 0
            promptTokens = value["prompt_tokens"]?.intValue ?? 0
            completionTokens = value["completion_tokens"]?.intValue ?? 0
            estimatedPromptTokens = value["estimated"]?["prompt_tokens"]?.intValue ?? 0
            estimatedCompletionTokens = value["estimated"]?["completion_tokens"]?.intValue ?? 0
        }

        /// The tokens it reported, prompt and answer together.
        public var reported: Int { promptTokens + completionTokens }
        /// The server's estimate, where the backend reported none.
        public var estimated: Int { estimatedPromptTokens + estimatedCompletionTokens }
    }

    /// `device:<name>`, `app:<name>`, `admin`, `anonymous:<address>` or `anonymous (others)`.
    public let key: String
    /// `device`, `app`, `admin` or `anonymous`; a later word kept.
    public let kind: String
    /// A device's or app's name; `nil` for the admin token and an unpaired caller.
    public let name: String?
    public let revoked: Bool
    public let addresses: [String]
    public let connected: Bool
    public let connectedSince: String?
    public let lastSeen: String?
    public let inFlight: [Call]
    public let sessions: [Session]
    public let requests: Requests
    public let backends: [BackendUse]
    public let tools: [String: Int]
    /// How many addresses `anonymous (others)` holds.
    public let folded: Int?

    public var id: String { key }

    init(value: JSONValue) {
        key = value["key"]?.stringValue ?? ""
        kind = value["kind"]?.stringValue ?? ""
        name = value["name"]?.stringValue
        revoked = value["revoked"]?.boolValue ?? false
        addresses = (value["addresses"]?.arrayValue ?? []).compactMap(\.stringValue)
        connected = value["connected"]?.boolValue ?? false
        connectedSince = value["connected_since"]?.stringValue
        lastSeen = value["last_seen"]?.stringValue
        inFlight = (value["in_flight"]?.arrayValue ?? []).map(Call.init(value:))
        sessions = (value["sessions"]?.arrayValue ?? []).map {
            Session(backend: $0["backend"]?.stringValue ?? "", turns: $0["turns"]?.intValue ?? 0, state: $0["state"]?.stringValue ?? "")
        }
        let counts = value["requests"]
        requests = Requests(
            ok: counts?["ok"]?.intValue ?? 0, refused: counts?["refused"]?.intValue ?? 0, failed: counts?["failed"]?.intValue ?? 0,
            cancelled: counts?["cancelled"]?.intValue ?? 0)
        backends = (value["backends"]?.arrayValue ?? []).map(BackendUse.init(value:))
        var tools: [String: Int] = [:]
        for (tool, count) in value["tools"]?.objectValue ?? [:] { tools[tool] = count.intValue ?? 0 }
        self.tools = tools
        folded = value["folded"]?.intValue
    }

    /// What the row is called: its name, else an unpaired caller's address,
    /// else its key.
    public var label: String {
        if let name, !name.isEmpty { return name }
        if kind == "anonymous", key.hasPrefix("anonymous:"), let address = addresses.first { return address }
        return key
    }
}

/// `serve activity --output-format json` (the CLI's 62e): who is connected to
/// this install's running server and what each credential has used since it
/// started. Every field kept in `document`.
public struct ServeActivity: Sendable, Equatable {
    /// When the server started (its table's since).
    public let since: String
    public let windowSeconds: Int
    public let rows: [ActivityRow]
    public let document: ReadDocument

    public init(document: ReadDocument) {
        self.document = document
        since = document.value["since"]?.stringValue ?? ""
        windowSeconds = document.value["window_seconds"]?.intValue ?? 0
        rows = (document.value["rows"]?.arrayValue ?? []).map(ActivityRow.init(value:))
    }

    /// Several servers of one install, as the CLI lists their documents: one
    /// read, every row, since the earliest start.
    init?(documents: [ReadDocument]) {
        guard let first = documents.first else { return nil }
        let all = documents.map(ServeActivity.init(document:))
        document = first
        since = all.map(\.since).filter { !$0.isEmpty }.min() ?? ""
        windowSeconds = all.map(\.windowSeconds).max() ?? 0
        rows = all.flatMap(\.rows)
    }

    /// What the CLI printed for several servers -- a list of their documents
    /// -- read; `nil` when it is not one.
    static func several(_ stdout: String) -> ServeActivity? {
        guard let list = JSONValue.parse(stdout)?.arrayValue, !list.isEmpty, list.allSatisfy({ $0.objectValue != nil }) else {
            return nil
        }
        return ServeActivity(documents: list.map(ReadDocument.init(value:)))
    }
}
