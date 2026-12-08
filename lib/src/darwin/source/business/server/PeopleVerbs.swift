import BusinessReads
import DataProtocol
import Foundation

/// An access change as `people access` takes it (the CLI's 63a and 63c): items
/// widened and narrowed, a preset written out again, the household key's
/// grant and its limit, the grant taken away, and the member's files root.
/// One change is one `people access` line, never one per item.
public struct AccessChange: Sendable, Equatable {
    /// `KIND:NAME` items, as `--allow` and `--deny` take them (`AppScope.Part.item`).
    public var allow: [String]
    public var deny: [String]
    public var preset: String?
    /// Metered backends granted on the household key, with `limit`.
    public var cloud: [String]
    /// `tokens:N/PERIOD` or `cost:N/PERIOD`.
    public var limit: String?
    public var noCloud: Bool
    /// An absolute folder, or `default`.
    public var filesRoot: String?

    public init(
        allow: [String] = [], deny: [String] = [], preset: String? = nil, cloud: [String] = [], limit: String? = nil,
        noCloud: Bool = false, filesRoot: String? = nil
    ) {
        self.allow = allow
        self.deny = deny
        self.preset = preset
        self.cloud = cloud
        self.limit = limit
        self.noCloud = noCloud
        self.filesRoot = filesRoot
    }

    /// Whether it changes nothing: nothing is run.
    public var isEmpty: Bool {
        allow.isEmpty && deny.isEmpty && preset == nil && cloud.isEmpty && limit == nil && !noCloud && filesRoot == nil
    }

    /// Whether it narrows what they may use: an item taken away, or the grant.
    public var narrows: Bool { !deny.isEmpty || noCloud }

    /// Its options, in the order the line takes them.
    var options: [Argv.Option] {
        allow.map { .value("--allow", $0) } + deny.map { .value("--deny", $0) } + cloud.map { .value("--cloud", $0) }
            + (preset.map { [.value("--preset", $0)] } ?? []) + (limit.map { [.value("--limit", $0)] } ?? [])
            + (noCloud ? [.flag("--no-cloud")] : []) + (filesRoot.map { [.value("--files-root", $0)] } ?? [])
    }
}

/// A usage period (the CLI's 63c `--period`).
public enum UsagePeriod: String, Sendable, CaseIterable, Identifiable {
    case day, week, month

    public var id: String { rawValue }
}

/// Every line the People place runs (GUI 10c): each a verb a person types at
/// the server Mac, run by the local `apogee` over pipes, every name after
/// `--` (`Argv`). The reads take `--output-format json` from the runner.
/// None of them returns anything a member said: the People place's reads are
/// these, `devices list`, `apps list` and `serve activity` alone.
public enum PeopleVerbs {
    /// The owner and members (63a).
    public static let list = ["people", "list"]
    /// Every person's use this month (63c): the list's rows.
    public static let usage = ["usage"]
    /// The stored keys by provider and date, never a key.
    public static let keys = ["auth", "list"]
    /// Each tool's install-wide level (63d: a grant beside an `allow` says so).
    public static let permissions = ["config", "get", "permissions"]

    /// One person's use over `period`, backend by backend (63c).
    public static func usage(_ name: String, period: UsagePeriod) -> [String] {
        Argv.line(["usage"], options: [.value("--person", name), .value("--period", period.rawValue), .value("--by", "backend")])
    }

    /// Their standing answers (63d): tool names and a count of websites.
    public static func personGrants(_ name: String) -> [String] {
        Argv.line(["people", "grants"], names: [name])
    }

    /// Every standing answer of theirs forgotten (63d).
    public static func forgetGrants(_ name: String) -> [String] {
        Argv.line(["people", "grants"], options: [.flag("--forget-all")], names: [name])
    }

    /// A member added with `preset` (Family when `nil`, as the CLI defaults),
    /// previewed (63h) or written -- the written one printing its person as
    /// JSON, its words with it. `--allow` and `--deny` eat a `--` directly
    /// after them, so another option always follows them.
    public static func add(_ name: String, preset: String?, allow: [String] = [], deny: [String] = [], dryRun: Bool) -> [String] {
        var options: [Argv.Option] = allow.map { .value("--allow", $0) } + deny.map { .value("--deny", $0) }
        if let preset { options.append(.value("--preset", preset)) }
        options.append(dryRun ? .flag("--dry-run") : .value("--output-format", "json"))
        return Argv.line(["people", "add"], options: options, names: [name])
    }

    /// One access change, previewed (63h) or written -- the written one in
    /// text, so it says when it applies.
    public static func access(_ name: String, _ change: AccessChange, dryRun: Bool) -> [String] {
        Argv.line(["people", "access"], options: change.options + [dryRun ? .flag("--dry-run") : .value("--output-format", "text")], names: [name])
    }

    /// `people rename NAME NEW` -- the owner's own name too (`owner`).
    public static func rename(_ name: String, to new: String) -> [String] {
        Argv.line(["people", "rename"], names: [name, new])
    }

    /// A member removed: the window asked first, and a pipe is not a terminal.
    public static func remove(_ name: String) -> [String] {
        Argv.line(["people", "remove"], options: [.flag("--yes")], names: [name])
    }

    /// The household key stored for `provider`, the key on standard input.
    public static func addKey(_ provider: String) -> [String] {
        Argv.line(["auth", "add"], options: [.flag("--stdin")], names: [provider])
    }

    /// A device's pairing code minted for a member (63a's `--for`).
    public static func pair(for name: String) -> [String] {
        Argv.line(["devices", "pair"], options: [.value("--for", name)])
    }

    /// A task limit read: `config get tasks.<key>`, a text answer (63e).
    public static func taskLimit(_ key: TaskLimitKey) -> [String] {
        switch key {
        case .ownerSlots: ["config", "get", "tasks.owner_slots"]
        case .memberSlots: ["config", "get", "tasks.member_slots"]
        case .perMember: ["config", "get", "tasks.per_member"]
        case .queuePerMember: ["config", "get", "tasks.queue_per_member"]
        }
    }

    /// A task limit set: `config set tasks.<key> <value>`.
    public static func setTaskLimit(_ key: TaskLimitKey, to value: String) -> [String] {
        Argv.line(["config", "set"], names: [key.path, value])
    }
}

extension ServerReader {
    /// People's read (GUI 10c).
    public func people() async -> ServerRead<People> {
        ServerRead(await runner.read(binary: binary, PeopleVerbs.list), decode: People.init(document:))
    }

    /// Everyone's use this month.
    public func usage() async -> ServerRead<UsageReport> {
        ServerRead(await runner.read(binary: binary, PeopleVerbs.usage), decode: UsageReport.init(document:))
    }

    /// One person's use over `period`, by backend.
    public func usage(_ name: String, period: UsagePeriod) async -> ServerRead<UsageReport> {
        ServerRead(await runner.read(binary: binary, PeopleVerbs.usage(name, period: period)), decode: UsageReport.init(document:))
    }

    public func keys() async -> ServerRead<StoredKeys> {
        ServerRead(await runner.read(binary: binary, PeopleVerbs.keys), decode: StoredKeys.init(document:))
    }

    public func grants(_ name: String) async -> ServerRead<PersonGrants> {
        ServerRead(await runner.read(binary: binary, PeopleVerbs.personGrants(name)), decode: PersonGrants.init(document:))
    }

    public func permissions() async -> ServerRead<ToolPermissions> {
        ServerRead(await runner.read(binary: binary, PeopleVerbs.permissions), decode: ToolPermissions.init(document:))
    }

    /// A member's add previewed (63h): nothing written.
    public func previewAdd(_ name: String, preset: String?) async -> ServerRead<PersonPreview> {
        ServerRead(await runner.read(binary: binary, PeopleVerbs.add(name, preset: preset, dryRun: true)), decode: PersonPreview.init(document:))
    }

    /// An access change previewed (63h): nothing written.
    public func previewAccess(_ name: String, _ change: AccessChange) async -> ServerRead<PersonPreview> {
        ServerRead(await runner.read(binary: binary, PeopleVerbs.access(name, change, dryRun: true)), decode: PersonPreview.init(document:))
    }

    /// One task limit, as `config get` prints it (text); `nil` when the
    /// binary has no such key (before the CLI's 63e) or it failed.
    public func taskLimit(_ key: TaskLimitKey) async -> String? {
        guard case .done(let stdout) = await runner.command(binary: binary, PeopleVerbs.taskLimit(key)) else { return nil }
        let value = stdout.trimmingCharacters(in: .whitespacesAndNewlines)
        return value.isEmpty ? nil : value
    }

    /// A code minted for `person` (63a's `--for`), or the owner's with none.
    public func pair(for person: String?) async -> ServerRead<PairingTicket> {
        guard let person else { return await pair() }
        let outcome = await runner.read(binary: binary, PeopleVerbs.pair(for: person))
        if case .document(let document) = outcome {
            guard let ticket = PairingTicket(document: document) else { return .failed("apogee printed no pairing offer") }
            return .read(ticket)
        }
        return ServerRead(failure: outcome)
    }
}
