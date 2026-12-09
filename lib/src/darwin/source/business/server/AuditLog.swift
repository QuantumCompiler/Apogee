import DataProtocol
import Foundation

/// Who an audit entry names (the CLI's 62f `Actor`, 63a's person): its kind
/// and, where they apply, its name, an app's device, a local actor's account
/// and how it ran, and the socket's peer.
public struct AuditActor: Sendable, Equatable {
    /// `local`, `admin`, `device`, `app`, `anonymous` or `unknown`; a later word kept.
    public let kind: String
    public let name: String?
    public let device: String?
    public let user: String?
    /// `terminal`, `pipe` or `machine`, for a local actor.
    public let via: String?
    public let peer: String?
    /// 63a's person, by id and by the name it is shown by.
    public let person: String?
    public let personName: String?

    init(value: JSONValue?) {
        kind = value?["kind"]?.stringValue ?? "unknown"
        name = value?["name"]?.stringValue
        device = value?["device"]?.stringValue
        user = value?["user"]?.stringValue
        via = value?["via"]?.stringValue
        peer = value?["peer"]?.stringValue
        person = value?["person"]?.stringValue
        personName = value?["person_name"]?.stringValue
    }
}

/// One entry of the audit log (the CLI's 62f `AuditEntry`): who did what to
/// what, when, through which door, and how it ended. Names and outcomes,
/// never contents: the CLI's entry has no field for a prompt, an answer, an
/// argument, a path or a secret, and neither has this.
public struct AuditEntry: Sendable, Equatable {
    /// UTC, with milliseconds.
    public let time: String
    public let actor: AuditActor
    /// `cli`, `admin`, `inference`, `harness`, `command` or `task`.
    public let door: String
    /// The command's words, or the method and route pattern.
    public let action: String
    public let target: [String]
    /// The allow-listed values the CLI keeps.
    public let detail: [String: String]
    /// `ok`, `refused` or `error`.
    public let outcome: String
    public let status: Int?
    /// An error's type, never its message.
    public let reason: String?
    public let backend: String?
    public let session: String?
    /// How many identical refusals one entry stands for.
    public let count: Int?

    init(value: JSONValue) {
        time = value["time"]?.stringValue ?? ""
        actor = AuditActor(value: value["actor"])
        door = value["door"]?.stringValue ?? ""
        action = value["action"]?.stringValue ?? ""
        target = (value["target"]?.arrayValue ?? []).compactMap(\.stringValue)
        var detail: [String: String] = [:]
        for (key, item) in value["detail"]?.objectValue ?? [:] { detail[key] = item.stringValue ?? item.serialized }
        self.detail = detail
        outcome = value["outcome"]?.stringValue ?? ""
        status = value["status"]?.intValue
        reason = value["reason"]?.stringValue
        backend = value["backend"]?.stringValue
        session = value["session"]?.stringValue
        count = value["count"]?.intValue
    }
}

/// `audit list --output-format json` (the CLI's 62f): the entries, newest
/// first as the CLI lists them, and what the log keeps. Every field kept in
/// `document`.
public struct AuditLog: Sendable, Equatable {
    public let entries: [AuditEntry]
    public let keepDays: Int
    /// The oldest and newest day kept; `nil` with none.
    public let oldest: String?
    public let newest: String?
    /// Lines that did not parse, left as written.
    public let skipped: Int
    /// Whether more matched than the list holds.
    public let truncated: Bool
    public let document: ReadDocument

    public init(document: ReadDocument) {
        self.document = document
        entries = (document.value["entries"]?.arrayValue ?? []).map(AuditEntry.init(value:))
        keepDays = document.value["keep_days"]?.intValue ?? 0
        oldest = document.value["oldest"]?.stringValue
        newest = document.value["newest"]?.stringValue
        skipped = document.value["skipped"]?.intValue ?? 0
        truncated = document.value["truncated"]?.boolValue ?? false
    }
}

/// Audit's filter by who (10a's): everyone, or one kind of actor -- the
/// CLI's own `--actor KIND`.
public enum AuditWho: String, Sendable, CaseIterable, Identifiable {
    case everyone, local, device, app

    public var id: String { rawValue }

    /// `--actor`'s word; `nil` for everyone.
    public var actor: String? {
        self == .everyone ? nil : rawValue
    }
}

/// Audit's filter by kind of act: everything, or one door -- the CLI's own
/// `--door` (the task door is declared and not yet written, so not offered).
public enum AuditKind: String, Sendable, CaseIterable, Identifiable {
    case everything, cli, admin, inference, harness, command

    public var id: String { rawValue }

    /// `--door`'s word; `nil` for everything.
    public var door: String? {
        self == .everything ? nil : rawValue
    }
}

/// What Audit asks for: by who and by kind, both the CLI's own filters, so
/// the newest entries listed are the newest that match.
public struct AuditFilter: Sendable, Equatable, Hashable {
    public let who: AuditWho
    public let kind: AuditKind

    public init(who: AuditWho = .everyone, kind: AuditKind = .everything) {
        self.who = who
        self.kind = kind
    }
}
