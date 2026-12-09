import DataProtocol
import Foundation

/// `serve status --output-format json` (the CLI's 62a, with 62b's `served`
/// and `drift` and 62d's `managed_by`): whether a server of this install runs,
/// and each one's record as the binary prints it. Typed where the window
/// reads it; every field kept in `document`, so a field a later binary adds
/// is carried, never dropped (the CLI's ADR 0006).
public struct ServeStatus: Sendable, Equatable {
    /// Whether any server of this install answered.
    public let running: Bool
    /// One per record, by pid, in the order printed.
    public let servers: [ServedServer]
    /// The document as it came.
    public let document: ReadDocument

    public init(document: ReadDocument) {
        self.document = document
        running = document.value["running"]?.boolValue ?? false
        servers = (document.value["servers"]?.arrayValue ?? []).map(ServedServer.init(value:))
    }

    /// The server the window shows: the first running one, else the first
    /// record -- a stale one's problem is what a stopped Mac says.
    public var server: ServedServer? {
        servers.first { $0.state == "running" } ?? servers.first
    }
}

/// One record of `serve status`: a server of this install, running or not.
public struct ServedServer: Sendable, Equatable {
    /// One backend it serves, and its load state (62a's words:
    /// `loaded`, `not_loaded`, `loading`, `error`, `nothing_to_load`; empty
    /// when only the record names it).
    public struct Backend: Sendable, Equatable {
        public let name: String
        public let isDefault: Bool
        public let state: String

        public init(name: String, isDefault: Bool, state: String) {
            self.name = name
            self.isDefault = isDefault
            self.state = state
        }
    }

    /// What the running server is doing now: its own `GET /v1/admin/status`.
    public struct Live: Sendable, Equatable {
        public let sessions: Int
        public let open: Int
        public let inFlight: Int
        public let jobs: Int

        public init(sessions: Int, open: Int, inFlight: Int, jobs: Int) {
            self.sessions = sessions
            self.open = open
            self.inFlight = inFlight
            self.jobs = jobs
        }
    }

    /// `running`, `stale` (its pid gone) or `unresponsive`; a later word kept.
    public let state: String
    /// Why it is not running, in the CLI's words.
    public let problem: String?
    public let pid: Int?
    /// Where clients reach it: `http://127.0.0.1:64661`.
    public let url: String
    public let port: Int?
    /// Served over TLS (`https`).
    public let tls: Bool
    /// Listening on loopback alone.
    public let loopback: Bool
    public let allowRemote: Bool
    public let devicesOnly: Bool
    public let tools: Bool
    /// When it started, as the CLI printed it (UTC).
    public let started: String
    public let version: String
    /// The background service's label when launchd started it (62d); `nil`
    /// for a server started at a prompt.
    public let managedBy: String?
    public let backends: [Backend]
    /// `nil` when it did not answer.
    public let live: Live?
    /// Each field the file holds that it does not serve (62b); `nil` from a
    /// server older than 62b, or one not running -- what is owed is then
    /// unknown, never "nothing".
    public let drift: [Drift]?
    /// The last reload, as the record keeps it.
    public let lastReload: ReloadResult?
    /// The record as it came.
    public let value: JSONValue

    public init(value: JSONValue) {
        self.value = value
        let record = value["record"] ?? .null
        let address = record["address"] ?? .null
        let flags = record["flags"] ?? .null
        let live = value["live"].flatMap { $0 == .null ? nil : $0 }
        state = value["state"]?.stringValue ?? (live == nil ? "stale" : "running")
        problem = value["problem"]?.stringValue
        pid = record["pid"]?.intValue
        url = address["url"]?.stringValue ?? ""
        port = address["port"]?.intValue
        tls = address["scheme"]?.stringValue == "https"
        loopback = address["loopback"]?.boolValue ?? false
        allowRemote = flags["allow_remote"]?.boolValue ?? false
        devicesOnly = flags["devices_only"]?.boolValue ?? false
        tools = flags["tools"]?.boolValue ?? false
        started = record["started"]?.stringValue ?? ""
        version = record["version"]?.stringValue ?? ""
        managedBy = record["managed_by"]?.stringValue
        let liveBackends = (live?["backends"]?.arrayValue ?? []).map { backend in
            Backend(
                name: backend["name"]?.stringValue ?? "", isDefault: backend["default"]?.boolValue ?? false,
                state: backend["state"]?.stringValue ?? "")
        }
        let recorded = record["backends"] ?? .null
        let servedDefault = recorded["default"]?.stringValue
        let served = (recorded["served"]?.arrayValue ?? []).compactMap(\.stringValue).map {
            Backend(name: $0, isDefault: $0 == servedDefault, state: "")
        }
        backends = liveBackends.isEmpty ? served : liveBackends
        self.live = live.map { live in
            Live(
                sessions: live["sessions"]?["live"]?.intValue ?? 0, open: live["connections"]?["open"]?.intValue ?? 0,
                inFlight: live["connections"]?["in_flight"]?.intValue ?? 0, jobs: live["jobs"]?["running"]?.intValue ?? 0)
        }
        drift = value["drift"]?.arrayValue.map { $0.map(Drift.init(value:)) }
        lastReload = record["last_reload"].flatMap(ReloadResult.init(value:))
    }

    /// Whether it runs.
    public var isRunning: Bool { state == "running" }

    /// The drift of `field` (`serve.port`), when the file and the server differ there.
    public func drift(of field: String) -> Drift? {
        drift?.first { $0.field == field }
    }
}

/// One field the file holds that the running server does not serve (62b):
/// what a reload applies (`unapplied`), what a flag of its start holds
/// (`held_by_flag`), or what only a restart applies (`restart`).
public struct Drift: Sendable, Equatable {
    public let field: String
    /// The file's value, as words: a string as it is, anything else as JSON.
    public let onDisk: String
    public let served: String
    public let status: String
    /// Why, in the CLI's words, where it said.
    public let why: String?

    public init(field: String, onDisk: String, served: String, status: String, why: String?) {
        self.field = field
        self.onDisk = onDisk
        self.served = served
        self.status = status
        self.why = why
    }

    init(value: JSONValue) {
        func words(_ value: JSONValue?) -> String { value?.stringValue ?? (value ?? .null).serialized }
        self.init(
            field: value["field"]?.stringValue ?? "", onDisk: words(value["on_disk"]), served: words(value["served"]),
            status: value["status"]?.stringValue ?? "", why: value["why"]?.stringValue)
    }
}

/// A reload (62b), as `serve reload` prints it and the record's `last_reload` keeps it.
public struct ReloadResult: Sendable, Equatable {
    public let at: String
    public let applied: [String]
    public let needsRestart: [String]
    public let heldByFlag: [String]
    /// Why the file was refused, in the CLI's words; `nil` when it was not.
    public let refused: String?

    public init(at: String, applied: [String], needsRestart: [String], heldByFlag: [String], refused: String?) {
        self.at = at
        self.applied = applied
        self.needsRestart = needsRestart
        self.heldByFlag = heldByFlag
        self.refused = refused
    }

    /// A reload's object; `nil` for `null` or anything else.
    public init?(value: JSONValue) {
        guard value.objectValue != nil else { return nil }
        func names(_ key: String) -> [String] { (value[key]?.arrayValue ?? []).compactMap(\.stringValue) }
        self.init(
            at: value["at"]?.stringValue ?? "", applied: names("applied"), needsRestart: names("needs_restart"),
            heldByFlag: names("held_by_flag"), refused: value["refused"]?["why"]?.stringValue)
    }

    /// What it did, as one line: `Reloaded: nothing changed`, or the fields
    /// applied, owed a restart and held by a flag.
    public var line: String {
        if let refused { return "The server kept what it serves: \(refused)" }
        var parts: [String] = []
        if !applied.isEmpty { parts.append("applied \(applied.joined(separator: ", "))") }
        if !needsRestart.isEmpty { parts.append("needs a restart for \(needsRestart.joined(separator: ", "))") }
        if !heldByFlag.isEmpty { parts.append("held by a flag: \(heldByFlag.joined(separator: ", "))") }
        return parts.isEmpty ? "Reloaded: nothing changed" : "Reloaded: " + parts.joined(separator: "; ")
    }
}
