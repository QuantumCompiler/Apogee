import DataProtocol
import Foundation

/// What an app may use (the CLI's 59f `AppScope`): five parts, each a list of
/// items as the CLI prints them. Unknown parts a later binary adds are left
/// in the document they came in.
public struct AppScope: Sendable, Equatable {
    /// The five parts, in the CLI's order.
    public enum Part: String, Sendable, CaseIterable, Identifiable {
        case backends, collections, tools, commands, tasks

        public var id: String { rawValue }

        /// The part's prefix on an `--allow` or `--deny` item (the CLI's
        /// `SCOPE_ITEM`): `backend:NAME`, `collection:NAME`, `tools:CLASS`,
        /// `command:WORDS`, `task:goal|recipe:NAME|agent:NAME`.
        public var prefix: String {
            switch self {
            case .backends: "backend"
            case .collections: "collection"
            case .tools: "tools"
            case .commands: "command"
            case .tasks: "task"
            }
        }

        /// `entry`, a listed item of this part, as `--allow` and `--deny` take it.
        public func item(_ entry: String) -> String {
            "\(prefix):\(entry)"
        }
    }

    public let backends: [String]
    public let collections: [String]
    public let tools: [String]
    public let commands: [String]
    public let tasks: [String]

    public init(backends: [String] = [], collections: [String] = [], tools: [String] = [], commands: [String] = [], tasks: [String] = []) {
        self.backends = backends
        self.collections = collections
        self.tools = tools
        self.commands = commands
        self.tasks = tasks
    }

    /// The scope object as the CLI prints it; an absent part is empty.
    public init(value: JSONValue?) {
        func items(_ key: String) -> [String] { (value?[key]?.arrayValue ?? []).compactMap(\.stringValue) }
        self.init(
            backends: items("backends"), collections: items("collections"), tools: items("tools"), commands: items("commands"),
            tasks: items("tasks"))
    }

    /// One part's items.
    public subscript(part: Part) -> [String] {
        switch part {
        case .backends: backends
        case .collections: collections
        case .tools: tools
        case .commands: commands
        case .tasks: tasks
        }
    }

    /// Whether no part holds anything.
    public var isEmpty: Bool { Part.allCases.allSatisfy { self[$0].isEmpty } }
}

/// Whose a device, an app or a pairing is (the CLI's 63a): the owner's when
/// it names nobody, else the member's name.
enum Whose {
    static func name(_ value: JSONValue?) -> String {
        guard let person = value, person.objectValue != nil else { return "Owner" }
        if person["owner"]?.boolValue == true { return "Owner" }
        return person["name"]?.stringValue ?? "Owner"
    }
}

/// A paired device, as `devices list` prints its row (the CLI's 59a, 62g's
/// mark, 63a's person). Never a token or its hash: the CLI's view
/// structurally lacks them.
public struct PairedDevice: Sendable, Equatable, Identifiable {
    public let name: String
    /// `device` or `script` (paired by token at a prompt); a later word kept.
    public let kind: String
    public let person: String
    public let pairedAt: String
    public let lastSeen: String
    /// The mark (62g): `nil` from a binary that prints none -- unknown,
    /// never off.
    public let admin: Bool?
    public let adminSince: String?

    public var id: String { name }

    init(value: JSONValue) {
        name = value["name"]?.stringValue ?? ""
        kind = value["kind"]?.stringValue ?? ""
        person = Whose.name(value["person"])
        pairedAt = value["paired_at"]?.stringValue ?? ""
        lastSeen = value["last_seen"]?.stringValue ?? ""
        admin = value["admin"]?.boolValue
        adminSince = value["admin_since"]?.stringValue
    }
}

/// A pairing, waiting or ended (the CLI's 62h `PendingView`): never its code,
/// its secret or a hash -- the CLI's view has no field for one, and neither
/// has this.
public struct PendingPairing: Sendable, Equatable, Identifiable {
    /// A random id, not derived from the code: what `devices pending cancel` takes.
    public let id: String
    /// `device` or `app`.
    public let kind: String
    public let name: String
    /// An app's device (`this machine` for one on the server); `nil` for a device.
    public let on: String?
    public let created: String
    public let expires: String
    public let attemptsLeft: Int
    /// `waiting`, `redeemed`, `cancelled`, `expired` or `burned`; a later word kept.
    public let state: String
    /// The name it paired as, once redeemed.
    public let pairedAs: String?
    /// The scope an app's pairing will mint.
    public let scope: AppScope?

    init(value: JSONValue) {
        id = value["id"]?.stringValue ?? ""
        kind = value["kind"]?.stringValue ?? ""
        name = value["name"]?.stringValue ?? ""
        on = value["on"]?.stringValue
        created = value["created"]?.stringValue ?? ""
        expires = value["expires"]?.stringValue ?? ""
        attemptsLeft = value["attempts_left"]?.intValue ?? 0
        state = value["state"]?.stringValue ?? ""
        pairedAs = value["paired_as"]?.stringValue
        scope = value["scope"].flatMap { $0.objectValue == nil ? nil : AppScope(value: $0) }
    }

    /// Whether its code can still be redeemed.
    public var isWaiting: Bool { state == "waiting" }
}

/// `devices list --output-format json` (the CLI's 59a and 62h): the paired
/// devices -- its app rows set apart, each by the device it runs on -- and
/// the pairings beside them. Every field kept in `document`.
public struct PairedDevices: Sendable, Equatable {
    public let devices: [PairedDevice]
    /// Each paired app's name by the device it runs on (59f): what revoking
    /// that device takes with it.
    public let appsByDevice: [String: [String]]
    public let pending: [PendingPairing]
    public let document: ReadDocument

    public init(document: ReadDocument) {
        self.document = document
        let rows = document.entries ?? []
        devices = rows.filter { $0["kind"]?.stringValue != "app" }.map(PairedDevice.init(value:))
        var apps: [String: [String]] = [:]
        for row in rows where row["kind"]?.stringValue == "app" {
            guard let device = row["device"]?.stringValue, let name = row["name"]?.stringValue else { continue }
            apps[device, default: []].append(name)
        }
        appsByDevice = apps
        pending = (document.value["pending"]?.arrayValue ?? []).map(PendingPairing.init(value:))
    }

    /// The apps on `device`, by name, as listed.
    public func apps(on device: String) -> [String] {
        appsByDevice[device] ?? []
    }
}

/// A paired app, as `apps list` prints its row (the CLI's 59f, 62h's
/// `requested` and `asks_for`, 63a's person): never its token or hash.
public struct PairedApp: Sendable, Equatable, Identifiable {
    public let name: String
    /// The device it runs on, or `this machine`.
    public let device: String
    public let person: String
    public let pairedAt: String
    public let lastSeen: String
    public let scope: AppScope
    /// What it asked for at its pairing; `nil` when it asked for nothing.
    public let requested: AppScope?
    /// The part of `requested` not already in `scope`.
    public let asksFor: AppScope
    /// What its scope holds that its person's access no longer allows (the
    /// CLI's 63a `beyond`): kept, and refused at the door. Empty from a
    /// binary before 63a.
    public let beyond: AppScope

    public var id: String { name }

    init(value: JSONValue) {
        name = value["name"]?.stringValue ?? ""
        device = value["device"]?.stringValue ?? ""
        person = Whose.name(value["person"])
        pairedAt = value["paired_at"]?.stringValue ?? ""
        lastSeen = value["last_seen"]?.stringValue ?? ""
        scope = AppScope(value: value["scope"])
        requested = value["requested"].flatMap { $0.objectValue == nil ? nil : AppScope(value: $0) }
        asksFor = AppScope(value: value["asks_for"])
        beyond = AppScope(value: value["beyond"])
    }

    /// Whether it asks for anything it has not been given.
    public var asksMore: Bool { !asksFor.isEmpty }
}

/// `apps list --output-format json` (the CLI's 59f and 62h): the paired apps
/// and their pairings. Every field kept in `document`.
public struct PairedApps: Sendable, Equatable {
    public let apps: [PairedApp]
    public let pending: [PendingPairing]
    public let document: ReadDocument

    public init(document: ReadDocument) {
        self.document = document
        apps = (document.entries ?? []).map(PairedApp.init(value:))
        pending = (document.value["pending"]?.arrayValue ?? []).map(PendingPairing.init(value:))
    }
}

/// `devices pending --output-format json` (the CLI's 62h): every pairing,
/// both kinds, and how each ended -- what the pairing sheet reads back.
public struct PendingPairings: Sendable, Equatable {
    public let rows: [PendingPairing]
    public let document: ReadDocument

    public init(document: ReadDocument) {
        self.document = document
        rows = (document.entries ?? []).map(PendingPairing.init(value:))
    }

    /// The pairing `id`, when listed.
    public func row(_ id: String) -> PendingPairing? {
        rows.first { $0.id == id }
    }
}
