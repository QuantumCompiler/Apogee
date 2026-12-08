import BusinessServer
import Foundation
import Observation

/// A person as People's list draws them (10a's `server:people`).
public struct PersonRow: Sendable, Equatable, Identifiable {
    public let name: String
    /// "Owner · this Mac’s account", or "Member · Family, edited".
    public let standing: String
    /// Their devices and apps, counted and named.
    public let devices: String
    /// Their use this period against their limit; empty when unread.
    public let use: String
    /// Whether any of their use is billed on the household key.
    public let billed: Bool
    public let isOwner: Bool
    /// The CLI's drift note -- the preset now covers more than their
    /// access -- with the `people access --preset` it names; empty when none.
    public let drift: String

    public var id: String { name }
}

/// One line of a member's page: its words, and whether it is billed (the
/// `model.api` mark), a warning, or struck through as beyond their access.
public struct PageLine: Sendable, Equatable, Identifiable {
    public enum Tone: Sendable, Equatable { case plain, billed, warning, beyond }

    public let text: String
    public let tone: Tone

    public init(_ text: String, _ tone: Tone = .plain) {
        self.text = text
        self.tone = tone
    }

    public var id: String { text }
}

/// One access part of a member's page: its words and its items.
public struct AccessPartLine: Sendable, Equatable, Identifiable {
    public let part: AppScope.Part
    public let items: String

    public var id: String { part.rawValue }
    public var title: String { part.words }
}

/// People (GUI 10c, drawn by 10a's `server:people` and `server:member`): the
/// owner first -- Rename, never Remove -- then each member with their preset,
/// devices, apps and use against their limit, billed use marked; a member's
/// page in six parts (Access, Devices and apps, Cloud key, Usage, Personal
/// data, Tasks); Add, Rename and Remove. Every read and change is the local
/// `apogee` over the window's pipes: `people`, `usage`, `auth list`,
/// `config get permissions`, `config get|set tasks.*`, `devices list`,
/// `apps list` and `serve activity` -- never a read that returns a member's
/// words (the allowlist the tests hold). Metadata only, the honesty line on
/// the list and on every page.
///
/// Against a binary without `people`, 10b's fallback from the CLI's own
/// refusal; a part whose verb the binary lacks says so in one line
/// (SwiftUI-free, ADR 0002).
@MainActor
@Observable
public final class PeopleViewModel {
    /// The list, `nil` until read.
    public private(set) var list: ServerRead<People>?
    /// Everyone's use this month: the list's rows, and which backends are billed.
    public private(set) var usage: ServerRead<UsageReport>?
    /// The member whose page is shown; `nil` for the list.
    public internal(set) var chosen: String?
    /// The page's period for Usage.
    public private(set) var period: UsagePeriod = .month
    /// The page's reads, each `nil` until made.
    public private(set) var personUsage: ServerRead<UsageReport>?
    public private(set) var grants: ServerRead<PersonGrants>?
    public private(set) var keys: ServerRead<StoredKeys>?
    public private(set) var permissions: ToolPermissions?
    /// The task limits read, by key; `nil` until read, empty when the binary has none (before 63e).
    public private(set) var taskLimits: [TaskLimitKey: String]?
    weak var window: ServerWindowViewModel?

    init() {}

    /// People's fallback against an older `apogee` (10a, `server:older`).
    public static let olderLine = "This server has one person, its owner. Members arrive with apogee 0.2.4."
    /// The honesty line (the user's call, 2026-11-14), on the list and on every page.
    public static let honestyLine = ActivityViewModel.honestyLine
    public static let emptyLine = "No members yet. Add one by name at this Mac, then pair their devices for them."
    /// A guest (Limited) on their page.
    public static let guestLine = "Nothing kept: their chats are never saved, recalled or captured."
    /// The member's refusal of a metered backend, as 63a says it.
    public static let meteredLine =
        "A member uses this server’s local models; a cloud backend needs the household key with a limit (Cloud key)."
    public static let olderGrantsLine = "This apogee doesn’t keep a member’s standing answers yet: people grants arrives with apogee 0.2.4."
    public static let olderTasksLine = "This apogee doesn’t limit tasks per person yet: the tasks limits arrive with apogee 0.2.4."
    public static let olderKeptLine = "This apogee doesn’t count what is kept of a member’s yet: the counts arrive with apogee 0.2.4."
    public static let countsLine = "Apogee doesn’t count a member’s chats and tasks: only what is kept of theirs, as counts."
    public static let olderUsageLine = "This apogee doesn’t count usage per person yet: usage arrives with apogee 0.2.4."

    public var honesty: String { Self.honestyLine }

    // MARK: - Reads

    /// The place in view, read: the list and this month's use -- and the
    /// page's use, where a page is shown.
    func read() async {
        guard let reader = window?.reader else { return }
        list = await reader.people()
        if list == .older { return }
        await readUsage()
        if let chosen, let window, window.offers("people", "list") {
            personUsage = await reader.usage(chosen, period: period)
        }
    }

    /// The list alone: what an app's scope editor needs for its ceiling.
    func readList() async {
        guard let reader = window?.reader else { return }
        list = await reader.people()
    }

    /// Everyone's use this month: the rows' figures, and the backends Activity marks billed.
    func readUsage() async {
        guard let reader = window?.reader else { return }
        usage = await reader.usage()
    }

    /// The stored keys alone: the grant sheet's backends, opened from the list.
    func readKeys() async {
        guard let reader = window?.reader else { return }
        keys = await reader.keys()
    }

    /// Everything read back after a change: the list, the use, the devices
    /// and apps, and the page's parts.
    var everything: @MainActor () async -> Void {
        { [weak self] in
            await self?.read()
            await self?.readPage()
        }
    }

    /// A member's page shown: its parts read.
    public func open(_ name: String) async {
        guard list?.value?.person(name)?.isOwner == false else { return }
        if chosen != name {
            personUsage = nil
            grants = nil
            taskLimits = nil
        }
        chosen = name
        await readPage()
        if let reader = window?.reader { personUsage = await reader.usage(name, period: period) }
    }

    /// Back to the list.
    public func close() {
        chosen = nil
    }

    /// The page's parts other than its use: devices and apps, the stored
    /// keys, the standing answers and the permissions beside them, the task limits.
    func readPage() async {
        guard let chosen, let window, let reader = window.reader else { return }
        await window.devices.read()
        await window.apps.read()
        keys = await reader.keys()
        if window.offers("people", "grants") {
            grants = await reader.grants(chosen)
            permissions = await reader.permissions().value
        } else {
            grants = .older
        }
        var limits: [TaskLimitKey: String] = [:]
        for key in TaskLimitKey.allCases {
            if let value = await reader.taskLimit(key) { limits[key] = value }
        }
        taskLimits = limits
    }

    /// Usage over another period.
    public func choose(period: UsagePeriod) async {
        guard period != self.period else { return }
        self.period = period
        personUsage = nil
        guard let chosen, let reader = window?.reader else { return }
        let asked = (chosen, period)
        let read = await reader.usage(chosen, period: period)
        if self.chosen == asked.0, self.period == asked.1 { personUsage = read }
    }

    /// A person removed: the page closed if it was theirs, everything read back.
    func removed(_ name: String) async {
        if chosen == name { chosen = nil }
        await everything()
        await window?.devicesAndApps()
    }

    // MARK: - The list

    /// The place's one line instead of its parts: the fallback, or the read's failure.
    public var fallback: String? {
        switch list {
        case .older: Self.olderLine
        case .failed(let words): words
        default: nil
        }
    }

    /// The owner first, then each member in the CLI's order.
    public var rows: [PersonRow] {
        guard let people = list?.value else { return [] }
        let owner = people.owner.map { [$0] } ?? []
        return (owner + people.members).map(row)
    }

    public var empty: String {
        guard let people = list?.value, people.members.isEmpty else { return "" }
        return Self.emptyLine
    }

    /// Whether Add is offered: the binary's `people` has `add`.
    public var canAdd: Bool { window?.offers("people", "add") ?? false }
    public var canRemove: Bool { window?.offers("people", "remove") ?? false }
    public var canRename: Bool { window?.offers("people", "rename") ?? false }

    func row(_ person: Person) -> PersonRow {
        let devices = Self.counted(person.devices, "device", "devices") + " · " + Self.counted(person.apps, "app", "apps")
        let used = usage?.value?.person(person.name)
        return PersonRow(
            name: person.name, standing: Self.standing(person), devices: devices, use: used.map { Self.use($0, person: person) } ?? "",
            billed: person.hasGrant, isOwner: person.isOwner, drift: drift(person))
    }

    static func standing(_ person: Person) -> String {
        if person.isOwner { return "Owner · this Mac’s account" }
        return "Member · " + presetWords(person)
    }

    /// The preset in the CLI's word, capitalized, "edited" when changed: "Family, edited".
    static func presetWords(_ person: Person) -> String {
        let preset = person.preset.map { $0.prefix(1).uppercased() + $0.dropFirst() } ?? "Their own access"
        return person.edited ? preset + ", edited" : preset
    }

    static func counted(_ names: [String], _ one: String, _ many: String) -> String {
        names.isEmpty ? "no \(many)" : "\(ServerTime.count(names.count, one, many)): \(names.joined(separator: ", "))"
    }

    /// Use this period against the limit, the billed part said so.
    static func use(_ used: PersonUsage, person: Person) -> String {
        var line = ServerTime.count(used.requests, "request", "requests") + " this period"
        if let limit = limitWords(used) { line += " · " + limit }
        if person.hasGrant, used.billedTokens > 0 || used.limitText != nil { line += ", billed" }
        return line
    }

    /// "800 of 1,000 tokens a month, 200 left" from the CLI's figures; `nil` with no limit.
    static func limitWords(_ used: PersonUsage) -> String? {
        guard let amount = used.limitAmount, let unit = used.limitUnit else { return nil }
        let left = used.remaining ?? 0
        let spent = max(0, amount - left + (used.over ?? 0))
        let period = used.limitText?.split(separator: "/").last.map { " a \($0)" } ?? ""
        let past = (used.over ?? 0) > 0 ? ", \(figure(used.over ?? 0, unit)) past it" : ", \(figure(left, unit)) left"
        return "\(figure(spent, unit, bare: true)) of \(figure(amount, unit))\(period)\(past)"
    }

    static func figure(_ value: Double, _ unit: String, bare: Bool = false) -> String {
        if unit == "cost" { return String(format: "%.2f", value) + (bare ? "" : " estimated") }
        let whole = Int(value.rounded()).formatted(.number.locale(Locale(identifier: "en_US")))
        return bare ? whole : "\(whole) tokens"
    }

    /// The drift note: the preset covers more today than the member's access.
    func drift(_ person: Person) -> String {
        guard person.drifted, let adds = person.presetAdds, let preset = person.preset else { return "" }
        return "\(preset.prefix(1).uppercased() + preset.dropFirst()) now also covers \(adds.words) -- apply it with people access --preset \(preset)"
    }

    // MARK: - A member's page

    /// The member shown, as last listed.
    public var member: Person? {
        guard let chosen, let person = list?.value?.person(chosen), !person.isOwner else { return nil }
        return person
    }

    /// Under their name.
    public var subtitle: String {
        guard let member else { return "" }
        return "Member · \(Self.presetWords(member)) · their access, never their contents"
    }

    /// Access, part by part, as the CLI lists it.
    public var accessParts: [AccessPartLine] {
        guard let access = member?.access else { return [] }
        return AppScope.Part.allCases.map { AccessPartLine(part: $0, items: access[$0].isEmpty ? "none" : access[$0].joined(separator: ", ")) }
    }

    /// Their standing answers (63d): tool names and a count of websites, a
    /// tool everyone may use said so; or the binary's lack in one line.
    public var grantLines: [PageLine] {
        switch grants {
        case .older: return [PageLine(Self.olderGrantsLine)]
        case .failed(let words): return [PageLine(words, .warning)]
        case nil: return []
        case .read(let grants):
            if grants.isEmpty { return [PageLine("No standing answers: they are asked each time.")] }
            let tools = grants.tools.map { tool in
                PageLine(
                    permissions?.allowed.contains(tool) == true
                        ? "\(tool) -- allowed for everyone by this server’s Permissions" : "\(tool): answered always")
            }
            let sites = grants.websites > 0 ? [PageLine(ServerTime.count(grants.websites, "website", "websites") + ": their names are theirs")] : []
            return tools + sites
        }
    }

    public var canForgetGrants: Bool { grants?.value.map { !$0.isEmpty } ?? false }

    /// Their devices, from `devices list`: name, kind, paired and last seen.
    public var deviceLines: [PageLine] {
        guard let member, let list = window?.devices.list?.value, let now = window?.now() else { return [] }
        return list.devices.filter { $0.person == member.name }.map {
            PageLine("\($0.name) · \($0.kind) · paired \(ServerTime.words($0.pairedAt, now: now)) · last seen \(ServerTime.words($0.lastSeen, now: now))")
        }
    }

    /// Their apps, from `apps list`, each part beyond their access struck through.
    public var appLines: [PageLine] {
        guard let member, let list = window?.apps.list?.value, let now = window?.now() else { return [] }
        return list.apps.filter { $0.person == member.name }.flatMap { app -> [PageLine] in
            let line = PageLine("\(app.name) · on \(app.device) · last seen \(ServerTime.words(app.lastSeen, now: now))")
            return app.beyond.isEmpty ? [line] : [line, PageLine("beyond \(member.name)’s access: \(app.beyond.words)", .beyond)]
        }
    }

    /// The stored keys, by provider and the day each was stored: never a key.
    public var keyLines: [PageLine] {
        switch keys {
        case .read(let keys):
            if keys.keys.isEmpty { return [PageLine("No key is stored on this Mac.")] }
            return keys.keys.map { PageLine("\($0.provider) · stored \(ServerTime.words($0.storedAt, now: window?.now() ?? Date()))") }
        case .failed(let words): return [PageLine(words, .warning)]
        default: return []
        }
    }

    /// The household key for this member: granted for which backends, with
    /// its limit, billed -- or not granted.
    public var grantLine: PageLine {
        guard let member else { return PageLine("") }
        guard let cloud = member.cloud else { return PageLine("This apogee doesn’t grant the household key yet: it arrives with apogee 0.2.4.") }
        guard !cloud.isEmpty else { return PageLine("Not granted: \(member.name) uses this server’s local models only.") }
        let limit = member.limit.map { " · up to \($0.text)" } ?? ""
        return PageLine("Granted for \(cloud.joined(separator: ", "))\(limit) · billed on the household key", .billed)
    }

    public var hasGrant: Bool { member?.hasGrant ?? false }

    /// Usage over the period, per backend: requests and tokens, billed
    /// marked, an estimate said; the limit and what is left.
    public var usageLines: [PageLine] {
        switch personUsage {
        case .older: return [PageLine(Self.olderUsageLine)]
        case .failed(let words): return [PageLine(words, .warning)]
        case nil: return []
        case .read(let report):
            guard let used = report.people.first else { return [PageLine("Nothing used this \(period.rawValue).")] }
            var lines = used.byBackend.map { backend -> PageLine in
                let requests = ServerTime.count(backend.requests, "request", "requests")
                let tokens: String =
                    backend.reportedTokens == 0 && backend.estimatedTokens > 0
                    ? "about \(ActivityViewModel.tokens(backend.estimatedTokens)), estimated"
                    : ActivityViewModel.tokens(backend.reportedTokens)
                        + (backend.estimatedTokens > 0 ? " and about \(backend.estimatedTokens) estimated" : "")
                let cost = backend.metered && backend.cost > 0 ? String(format: " · %.2f %@ estimated", backend.cost, report.currency) : ""
                return PageLine("\(backend.backend): \(requests), \(tokens)\(cost)\(backend.metered ? " · billed" : "")", backend.metered ? .billed : .plain)
            }
            if lines.isEmpty { lines.append(PageLine("Nothing used this \(period.rawValue).")) }
            if let limit = Self.limitWords(used) {
                let resets = used.resetsOn.map { " · resets \($0)" } ?? ""
                lines.append(PageLine("Limit: \(limit)\(resets)", (used.remaining ?? 1) <= 0 ? .warning : .billed))
            }
            if used.refusals > 0 { lines.append(PageLine(ServerTime.count(used.refusals, "call refused", "calls refused") + " at the limit", .warning)) }
            return lines
        }
    }

    /// Personal data, as counts (63f) and the collections handed out by name;
    /// a guest's "nothing kept".
    public var dataLines: [PageLine] {
        guard let member else { return [] }
        if !member.keeps { return [PageLine(Self.guestLine)] }
        var lines: [PageLine] = []
        if let kept = member.kept {
            lines.append(
                PageLine(
                    "\(ServerTime.count(kept.notes, "note", "notes")) · \(ServerTime.count(kept.collections, "collection", "collections")) of their own"
                        + (kept.collectionsBytes > 0 ? " (\(ByteCountFormatter.string(fromByteCount: Int64(kept.collectionsBytes), countStyle: .file)))" : "")))
        } else {
            lines.append(PageLine(Self.olderKeptLine))
        }
        let handed = member.access?.collections ?? []
        lines.append(PageLine(handed.isEmpty ? "No shared collection is handed out to them." : "Shared collections handed out: \(handed.joined(separator: ", "))"))
        lines.append(PageLine(Self.countsLine))
        return lines
    }

    /// The task limits (63e), each install-wide; or the binary's lack.
    public var taskLines: [(key: TaskLimitKey, value: String)] {
        guard let taskLimits else { return [] }
        return TaskLimitKey.allCases.compactMap { key in taskLimits[key].map { (key, $0) } }
    }

    public var tasksNote: String {
        guard let taskLimits else { return "" }
        return taskLimits.isEmpty ? Self.olderTasksLine : "Each limit is this server’s, the same for every member; a change applies now."
    }

    // MARK: - Acts

    public func add() {
        window?.openAddPerson()
    }

    public func rename(_ name: String) {
        let owner = list?.value?.person(name)?.isOwner ?? false
        window?.askRename(RenameSubject(owner ? .owner : .person, name))
    }

    public func remove(_ name: String) {
        guard list?.value?.person(name)?.isOwner == false else { return }
        window?.ask(.removePerson(name))
    }

    public func editAccess(_ name: String) async {
        await window?.openAccess(name)
    }

    public func grantKey(_ name: String) async {
        await window?.openGrant(name)
    }

    public func revokeGrant(_ name: String) {
        window?.ask(.revokeGrant(name))
    }

    public func forgetGrants(_ name: String) {
        window?.ask(.forgetGrants(name))
    }

    /// Pair a device for them: 10d's sheet with `--for`.
    public func pairDevice(for name: String) async {
        await window?.openPairing(for: name)
    }

    /// The drift note's button: the preset written out again.
    public func applyPreset(_ name: String) async {
        guard let preset = list?.value?.person(name)?.preset else { return }
        await window?.change(PeopleVerbs.access(name, AccessChange(preset: preset), dryRun: false), readBack: everything)
    }

    /// A task limit set, read back: `config set tasks.<key>`, applying now (62b).
    public func setTaskLimit(_ key: TaskLimitKey, to value: String) async {
        let value = value.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !value.isEmpty, taskLimits?[key] != value else { return }
        await window?.change(
            PeopleVerbs.setTaskLimit(key, to: value), words: { $0.succeeded ? "\(key.path) is \(value): applies now" : nil },
            readBack: everything)
    }

    /// What Remove asks: every device and app it revokes, and what happens to their data.
    func removeWords(_ name: String) -> ConfirmWords {
        let person = list?.value?.person(name)
        let revokes = (person?.devices ?? []) + (person?.apps ?? [])
        let revoking = revokes.isEmpty ? "They have no device or app to revoke." : "Their devices and apps are revoked: \(revokes.joined(separator: ", "))."
        let data: String =
            if person?.keeps == false { "Nothing of theirs is kept." }
            else if person?.kept != nil { "Everything kept of theirs on this server is deleted: their chats, recall and tasks." }
            else { "Their saved data stays on this Mac." }
        return ConfirmWords(title: "Remove \(name)?", body: "\(revoking) \(data)", confirm: "Remove", destructive: true)
    }
}
