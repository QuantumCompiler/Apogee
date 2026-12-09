import DataProtocol
import Foundation

/// A number the CLI printed, whole or not.
func number(_ value: JSONValue?) -> Double? {
    if case .number(let number) = value { number } else { nil }
}

/// A member's limit on the household key (the CLI's 63c): tokens or
/// estimated cost over a day, a week or a month, as `people list` prints it.
public struct PersonLimit: Sendable, Equatable {
    /// The limit as `--limit` takes it: `tokens:1000/month`.
    public let text: String
    /// `tokens` or `cost`; a later word kept.
    public let unit: String
    public let amount: Double
    /// `day`, `week` or `month`; a later word kept.
    public let period: String

    init?(value: JSONValue?) {
        guard let value, value.objectValue != nil else { return nil }
        text = value["text"]?.stringValue ?? ""
        unit = value["unit"]?.stringValue ?? ""
        amount = number(value["amount"]) ?? 0
        period = value["period"]?.stringValue ?? ""
    }
}

/// What is kept of a member's on this server, as counts (the CLI's 63f):
/// never a title, a name of a note, or a preview.
public struct PersonKept: Sendable, Equatable {
    public let notes: Int
    public let collections: Int
    public let collectionsBytes: Int

    init?(value: JSONValue?) {
        guard let value, value.objectValue != nil else { return nil }
        notes = value["notes"]?.intValue ?? 0
        collections = value["collections"]?.intValue ?? 0
        collectionsBytes = value["collections_bytes"]?.intValue ?? 0
    }
}

/// A person as `people list` prints them (the CLI's 63a, with 63c's grant and
/// 63f's counts): the owner, or a member with their preset and access, their
/// devices and apps by name. Metadata only: the CLI's view has no field for a
/// token, a hash or anything a member said, and neither has this.
public struct Person: Sendable, Equatable, Identifiable {
    /// `owner`, or the member's `p_…` id; `nil` for a person not yet added (a dry run).
    public let personID: String?
    public let name: String
    public let isOwner: Bool
    /// `full`, `family` or `limited` as the CLI says it; `nil` for the owner.
    public let preset: String?
    /// Whether the access was changed from its preset's.
    public let edited: Bool
    /// The access (59f's `AppScope` parts); `nil` for the owner, who has every right.
    public let access: AppScope?
    /// Whether anything of theirs is kept: a guest (Limited) keeps nothing.
    public let keeps: Bool
    public let devices: [String]
    public let apps: [String]
    /// The metered backends granted on the household key (63c); empty when
    /// none is, `nil` from a binary before 63c.
    public let cloud: [String]?
    public let limit: PersonLimit?
    public let kept: PersonKept?
    /// What the preset would add today that the access lacks (63a's drift);
    /// `nil` or empty when nothing.
    public let presetAdds: AppScope?
    /// A file from before 63c's split whose `write` keeps the shell.
    public let shellFromWrite: Bool
    public let addedAt: String?

    public var id: String { personID ?? name }

    init(value: JSONValue) {
        personID = value["id"]?.stringValue
        name = value["name"]?.stringValue ?? ""
        isOwner = value["owner"]?.boolValue ?? false
        preset = value["preset"]?.stringValue
        edited = value["edited"]?.boolValue ?? false
        access = value["access"].flatMap { $0.objectValue == nil ? nil : AppScope(value: $0) }
        keeps = value["keeps"]?.boolValue ?? true
        devices = (value["devices"]?.arrayValue ?? []).compactMap(\.stringValue)
        apps = (value["apps"]?.arrayValue ?? []).compactMap(\.stringValue)
        cloud = value["cloud"]?.arrayValue.map { $0.compactMap(\.stringValue) }
        limit = PersonLimit(value: value["limit"])
        kept = PersonKept(value: value["kept"])
        presetAdds = value["preset_adds"].flatMap { $0.objectValue == nil ? nil : AppScope(value: $0) }
        shellFromWrite = value["shell_from_write"]?.boolValue ?? false
        addedAt = value["added_at"]?.stringValue
    }

    /// Whether the household key is theirs for any backend.
    public var hasGrant: Bool { !(cloud ?? []).isEmpty }

    /// Whether the preset now covers more than their access (63a's drift note).
    public var drifted: Bool { !(presetAdds?.isEmpty ?? true) }
}

/// `people list --output-format json` (the CLI's 63a): the owner first, then
/// each member in the CLI's order. Every field kept in `document`.
public struct People: Sendable, Equatable {
    public let people: [Person]
    public let document: ReadDocument

    public init(document: ReadDocument) {
        self.document = document
        people = (document.entries ?? []).map(Person.init(value:))
    }

    /// The owner -- the CLI lists them first, named "Owner" until renamed.
    public var owner: Person? { people.first(where: \.isOwner) }
    /// The members, in the CLI's order.
    public var members: [Person] { people.filter { !$0.isOwner } }

    /// The person named `name`, as listed.
    public func person(_ name: String) -> Person? {
        people.first { $0.name == name }
    }
}

/// What a change would leave, before anything is written (the CLI's 63h:
/// `people add|access … --dry-run --output-format json`): the person as it
/// would be, the CLI's plain words, the disk sentence (add), and whether
/// anything would change (access). The app expands no preset itself.
public struct PersonPreview: Sendable, Equatable {
    public let person: Person
    /// The access and allowance in the CLI's plain words.
    public let words: String
    /// "Apogee never shows you …'s chats, but whoever controls this Mac can still read its disk…" (add).
    public let disk: String?
    /// Whether the access change would change anything (access).
    public let changed: Bool?
    public let dryRun: Bool

    public init(document: ReadDocument) {
        person = Person(value: document.value)
        words = document.value["words"]?.stringValue ?? ""
        disk = document.value["disk"]?.stringValue
        changed = document.value["changed"]?.boolValue
        dryRun = document.value["dry_run"]?.boolValue ?? false
    }

    /// The plain words `people add --output-format json` printed for the
    /// person it wrote; `nil` when its output is no such document.
    public static func words(added stdout: String) -> String? {
        ReadDocument(text: stdout)?.value["words"]?.stringValue
    }
}

/// One backend's use by one person over a period (the CLI's 63c, `usage
/// --by backend`): requests, calls and tokens, whether it is metered -- billed
/// on the household key -- and whether any of it is the server's estimate.
public struct BackendUsage: Sendable, Equatable, Identifiable {
    public let backend: String
    public let metered: Bool
    public let requests: Int
    public let calls: Int
    public let promptTokens: Int
    public let completionTokens: Int
    /// Tokens the server estimated where the backend reported none.
    public let estimatedTokens: Int
    public let cost: Double
    public let costEstimated: Bool
    public let refusals: Int

    public var id: String { backend }

    init(value: JSONValue) {
        backend = value["backend"]?.stringValue ?? ""
        metered = value["metered"]?.boolValue ?? false
        requests = value["requests"]?.intValue ?? 0
        calls = value["calls"]?.intValue ?? 0
        promptTokens = value["prompt_tokens"]?.intValue ?? 0
        completionTokens = value["completion_tokens"]?.intValue ?? 0
        estimatedTokens = value["estimated_tokens"]?.intValue ?? 0
        cost = number(value["cost"]) ?? 0
        costEstimated = value["cost_estimated"]?.boolValue ?? false
        refusals = value["refusals"]?.intValue ?? 0
    }

    /// The tokens the backend reported.
    public var reportedTokens: Int { promptTokens + completionTokens }
}

/// One person's use over the period (the CLI's 63c): their totals, their
/// limit and how much of it is left, and -- asked `--by backend` -- each backend's.
public struct PersonUsage: Sendable, Equatable, Identifiable {
    public let personID: String
    public let name: String
    public let isOwner: Bool
    public let requests: Int
    public let calls: Int
    public let promptTokens: Int
    public let completionTokens: Int
    public let estimatedTokens: Int
    public let cost: Double
    public let costEstimated: Bool
    public let refusals: Int
    public let lastUsed: String?
    /// The limit's text (`tokens:1000/month`), unit, amount, how much of it
    /// is used and the day it resets; `nil` with no limit.
    public let limitText: String?
    public let limitUnit: String?
    public let limitAmount: Double?
    public let limitUsed: Double?
    public let resetsOn: String?
    /// What is left of the limit, and how far past it (each `nil` with no limit).
    public let remaining: Double?
    public let over: Double?
    public let byBackend: [BackendUsage]

    public var id: String { personID }

    init(value: JSONValue) {
        personID = value["id"]?.stringValue ?? ""
        name = value["name"]?.stringValue ?? ""
        isOwner = value["owner"]?.boolValue ?? false
        let used = value["used"]
        requests = used?["requests"]?.intValue ?? 0
        calls = used?["calls"]?.intValue ?? 0
        promptTokens = used?["prompt_tokens"]?.intValue ?? 0
        completionTokens = used?["completion_tokens"]?.intValue ?? 0
        estimatedTokens = used?["estimated_tokens"]?.intValue ?? 0
        cost = number(used?["cost"]) ?? 0
        costEstimated = used?["cost_estimated"]?.boolValue ?? false
        refusals = value["refusals"]?.intValue ?? 0
        lastUsed = value["last_used"]?.stringValue
        let limit = value["limit"]
        limitText = limit?["text"]?.stringValue
        limitUnit = limit?["unit"]?.stringValue
        limitAmount = number(limit?["amount"])
        limitUsed = number(limit?["used"])
        resetsOn = limit?["resets_on"]?.stringValue
        remaining = number(value["remaining"])
        over = number(value["over"])
        byBackend = (value["by_backend"]?.arrayValue ?? []).map(BackendUsage.init(value:))
    }

    /// The tokens spent on metered backends, as the CLI broke them down: the billed part.
    public var billedTokens: Int {
        byBackend.filter(\.metered).reduce(0) { $0 + $1.reportedTokens + $1.estimatedTokens }
    }
}

/// `usage --output-format json` (the CLI's 63c): each person's use over one
/// period, the currency an estimated cost is in. Read for this period only.
public struct UsageReport: Sendable, Equatable {
    public let people: [PersonUsage]
    public let currency: String
    /// `day`, `week` or `month`, and where the period starts and ends.
    public let period: String
    public let start: String
    public let end: String
    public let document: ReadDocument

    public init(document: ReadDocument) {
        self.document = document
        people = (document.value["people"]?.arrayValue ?? []).map(PersonUsage.init(value:))
        currency = document.value["currency"]?.stringValue ?? "USD"
        period = document.value["period"]?["unit"]?.stringValue ?? ""
        start = document.value["period"]?["start"]?.stringValue ?? ""
        end = document.value["period"]?["end"]?.stringValue ?? ""
    }

    /// `name`'s use, as listed.
    public func person(_ name: String) -> PersonUsage? {
        people.first { $0.name == name }
    }

    /// Every backend the report counts as metered: billed on the household key.
    public var meteredBackends: Set<String> {
        Set(people.flatMap(\.byBackend).filter(\.metered).map(\.backend))
    }
}

/// `auth list --output-format json`: each stored key by provider and the day
/// it was stored, never the key -- the CLI prints none -- and the backends
/// that bill a provider, with where each finds its key.
public struct StoredKeys: Sendable, Equatable {
    public struct Key: Sendable, Equatable, Identifiable {
        public let provider: String
        public let storedAt: String
        public var id: String { provider }
    }

    public struct Backend: Sendable, Equatable, Identifiable {
        public let name: String
        public let type: String
        /// `store`, `env`, `config` or `none`: where its key comes from.
        public let source: String
        public var id: String { name }
    }

    public let keys: [Key]
    public let backends: [Backend]

    public init(document: ReadDocument) {
        keys = (document.entries ?? []).map {
            Key(provider: $0["provider"]?.stringValue ?? "", storedAt: $0["stored_at"]?.stringValue ?? "")
        }
        backends = (document.value["backends"]?.arrayValue ?? []).map {
            Backend(name: $0["name"]?.stringValue ?? "", type: $0["type"]?.stringValue ?? "", source: $0["source"]?.stringValue ?? "")
        }
    }
}

/// A member's standing answers (the CLI's 63d, `people grants NAME`): the tool
/// names they answered "always" for, and a count of websites -- never the
/// websites, whose names read as contents.
public struct PersonGrants: Sendable, Equatable {
    public let tools: [String]
    public let websites: Int

    public init(document: ReadDocument) {
        tools = (document.value["tools"]?.arrayValue ?? []).compactMap { $0["name"]?.stringValue ?? $0.stringValue }
        websites = document.value["websites"]?.intValue ?? 0
    }

    public var isEmpty: Bool { tools.isEmpty && websites == 0 }
}

/// `config get permissions --output-format json`: each tool's install-wide
/// level, so a member's grant of a tool everyone may use is said so (63d).
public struct ToolPermissions: Sendable, Equatable {
    /// The tools allowed for everyone, without asking.
    public let allowed: Set<String>

    public init(document: ReadDocument) {
        allowed = Set(
            (document.entries ?? []).filter { $0["level"]?.stringValue == "allow" }.compactMap { $0["tool"]?.stringValue })
    }
}

/// The task limits the owner sets (the CLI's 63e), each a `tasks.*` key read
/// by `config get` and set by `config set`, one install-wide value each.
public enum TaskLimitKey: String, Sendable, CaseIterable, Identifiable {
    case ownerSlots = "owner_slots"
    case memberSlots = "member_slots"
    case perMember = "per_member"
    case queuePerMember = "queue_per_member"

    public var id: String { rawValue }

    /// Its key path: `tasks.owner_slots`.
    public var path: String { "tasks." + rawValue }

    /// What it limits, in words.
    public var words: String {
        switch self {
        case .ownerSlots: "Tasks the owner runs at once"
        case .memberSlots: "Tasks members run at once, in all"
        case .perMember: "Tasks each member runs at once"
        case .queuePerMember: "Tasks each member may have waiting"
        }
    }
}
