import BusinessReads
import BusinessServer
import Foundation
import Observation

/// A preset as the add sheet offers it: the CLI's word and its one-line
/// description from `people add --help` (63a). The plain words of what it
/// holds come from the CLI's dry run, never from here.
public struct PresetChoice: Sendable, Equatable, Identifiable {
    public let word: String
    public let title: String
    public let description: String

    public var id: String { word }

    public static let all = [
        PresetChoice(word: "family", title: "Family", description: "This server’s local models, reading and the web, and goal tasks (the default)."),
        PresetChoice(word: "full", title: "Full", description: "Also editing and writing, every collection and more commands."),
        PresetChoice(word: "limited", title: "Limited", description: "A guest: the default model alone, and nothing of theirs is kept."),
    ]
}

/// Add a person (GUI 10c): a name and a preset (Family preselected, as the
/// CLI defaults), the CLI's plain words and its disk sentence shown first
/// from `people add --dry-run` (63h), then `people add`, read back, and the
/// new member's page opened. A refusal is drawn in the CLI's words
/// (SwiftUI-free, ADR 0002).
@MainActor
@Observable
public final class AddPersonViewModel {
    public var name = ""
    public var preset = "family"
    /// The dry run's answer for the name and preset it was asked for.
    public private(set) var preview: PersonPreview?
    /// A refusal, in the CLI's words.
    public private(set) var refusal: String?
    /// What the preview was asked for: it stands only while the form still says it.
    private var asked: (name: String, preset: String)?
    private weak var window: ServerWindowViewModel?

    init(window: ServerWindowViewModel) {
        self.window = window
    }

    private var trimmed: String { name.trimmingCharacters(in: .whitespacesAndNewlines) }

    /// The preview stands for the form as it is now.
    public var previewStands: Bool { asked.map { $0.name == trimmed && $0.preset == preset } ?? false && preview != nil }

    /// Add is offered only once the CLI said what the form would hold.
    public var canAdd: Bool { previewStands && refusal == nil }

    /// `people add NAME --preset P --dry-run`: nothing written.
    public func previewAdd() async {
        let name = trimmed
        guard !name.isEmpty, let reader = window?.reader else {
            preview = nil
            refusal = nil
            return
        }
        let ask = (name: name, preset: preset)
        let read = await reader.previewAdd(name, preset: preset)
        guard trimmed == ask.name, preset == ask.preset else { return }
        asked = ask
        switch read {
        case .read(let preview):
            self.preview = preview
            refusal = nil
        case .older:
            preview = nil
            refusal = "This apogee doesn’t add people yet: people arrives with apogee 0.2.4."
        case .failed(let words):
            preview = nil
            refusal = words
        }
    }

    /// `people add`, the person's words said, the list read back and their page opened.
    public func add() async {
        guard canAdd, let window else { return }
        let name = trimmed
        let outcome = await window.change(
            PeopleVerbs.add(name, preset: preset, dryRun: false),
            words: { outcome in
                guard case .done(let stdout) = outcome else { return nil }
                return PersonPreview.words(added: stdout)
            }, readBack: window.people.everything)
        guard let outcome else { return }
        if let failure = outcome.failure {
            refusal = failure
            return
        }
        window.closePeopleSheet()
        await window.people.open(name)
    }
}

/// A member's access, part by part (GUI 10c, 10a's `server:member`): each
/// item a toggle, the tool classes offered whole, an item added by name; a
/// metered backend shown as not theirs, with 63a's line; the files root a
/// row of its own. Every change waits for Apply, previewed first by
/// `people access --dry-run` (63h) -- the CLI's words, and whether anything
/// changes -- then one `people access` with every `--allow` and `--deny`.
/// Narrowing says what it closes now (the member's sessions and requests
/// running, from 62e's activity), widening that it applies to what they
/// start next (SwiftUI-free, ADR 0002).
@MainActor
@Observable
public final class AccessEditorViewModel {
    /// One item's toggle.
    public struct Item: Sendable, Equatable, Identifiable {
        public let entry: String
        public let on: Bool
        public var id: String { entry }
    }

    /// One part's row.
    public struct PartRow: Sendable, Equatable, Identifiable {
        public let part: AppScope.Part
        public let items: [Item]
        public var id: String { part.rawValue }
        public var title: String { part.words }
    }

    public let person: String
    /// Items added and taken away, as `--allow` and `--deny` take them.
    public private(set) var allow: [String] = []
    public private(set) var deny: [String] = []
    /// The files root typed, `default` for the member's own; empty leaves it.
    public var filesRoot = ""
    public private(set) var preview: PersonPreview?
    public private(set) var refusal: String?
    private var asked: AccessChange?
    private weak var window: ServerWindowViewModel?

    /// The tool classes a member's access can hold (59f, 63c's `shell`).
    public static let toolClasses = ["read", "outbound", "edit", "write", "shell"]

    init(window: ServerWindowViewModel, person: String) {
        self.window = window
        self.person = person
    }

    /// Opened: who is running what now read, for what narrowing closes.
    func opened() async {
        guard let window, window.hasActivity else { return }
        await window.activity.read()
    }

    private var member: Person? { window?.people.list?.value?.person(person) }
    private var access: AppScope { member?.access ?? AppScope() }

    /// Each part's items: what the access holds, the tool classes, and what was added -- each on or off.
    public var rows: [PartRow] {
        AppScope.Part.allCases.map { part in
            var entries = access[part]
            if part == .tools { entries += Self.toolClasses.filter { !entries.contains($0) } }
            for item in allow where item.hasPrefix(part.prefix + ":") {
                let entry = String(item.dropFirst(part.prefix.count + 1))
                if !entries.contains(entry) { entries.append(entry) }
            }
            return PartRow(part: part, items: entries.map { Item(entry: $0, on: isOn(part, $0)) })
        }
    }

    private func isOn(_ part: AppScope.Part, _ entry: String) -> Bool {
        let item = part.item(entry)
        if allow.contains(item) { return true }
        if deny.contains(item) { return false }
        return access[part].contains(entry)
    }

    /// One item turned on or off: an `--allow` or a `--deny`, or neither
    /// when it is back as the access holds it.
    public func toggle(_ part: AppScope.Part, _ entry: String) {
        let item = part.item(entry)
        let held = access[part].contains(entry)
        if isOn(part, entry) {
            allow.removeAll { $0 == item }
            if held && !deny.contains(item) { deny.append(item) }
        } else {
            deny.removeAll { $0 == item }
            if !held && !allow.contains(item) { allow.append(item) }
        }
        preview = nil
        refusal = nil
    }

    /// An item typed for `part`, turned on.
    public func add(_ part: AppScope.Part, _ entry: String) {
        let entry = entry.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !entry.isEmpty, !isOn(part, entry) else { return }
        toggle(part, entry)
    }

    /// The metered backends, never a member's by `--allow`: each with 63a's line.
    public var metered: [String] {
        let keys = window?.people.keys?.value?.backends.map(\.name) ?? []
        let billed = window?.people.usage?.value?.meteredBackends ?? []
        return Array(Set(keys).union(billed).union(member?.cloud ?? [])).sorted()
    }

    /// The change as it stands.
    public var change: AccessChange {
        let root = filesRoot.trimmingCharacters(in: .whitespacesAndNewlines)
        return AccessChange(allow: allow, deny: deny, filesRoot: root.isEmpty ? nil : root)
    }

    /// What applying would close now, or that it applies to what they start next.
    public var appliesWords: String {
        let change = change
        guard !change.isEmpty else { return "" }
        guard change.narrows else { return "It applies to what \(person) starts next." }
        let names = Set((member?.devices ?? []) + (member?.apps ?? []))
        let rows = window?.activity.list?.value?.rows.filter { $0.name.map(names.contains) ?? false } ?? []
        let sessions = rows.reduce(0) { $0 + $1.sessions.count }
        let running = rows.reduce(0) { $0 + $1.inFlight.filter { $0.state != "attached" }.count }
        let closes: String =
            sessions + running == 0
            ? "nothing of \(person)’s is running now"
            : "\(ServerTime.count(sessions, "live session", "live sessions")) and \(ServerTime.count(running, "request", "requests")) running now are held to it, and a running task of theirs halts"
        return "It applies now: \(closes)."
    }

    /// `people access … --dry-run`: the CLI's words, nothing written.
    public func previewChange() async {
        let change = change
        guard !change.isEmpty, let reader = window?.reader else { return }
        let read = await reader.previewAccess(person, change)
        guard change == self.change else { return }
        asked = change
        switch read {
        case .read(let preview):
            self.preview = preview
            refusal = nil
        case .older:
            preview = nil
            refusal = "This apogee doesn’t change a member’s access yet: people access arrives with apogee 0.2.4."
        case .failed(let words):
            preview = nil
            refusal = words
        }
    }

    /// Apply is offered once the CLI said what it would leave, and something changes.
    public var canApply: Bool { asked == change && preview != nil && refusal == nil && preview?.changed != false }

    /// One `people access` for every change, read back; a refusal kept in the sheet.
    public func apply() async {
        guard canApply, let window else { return }
        let outcome = await window.change(PeopleVerbs.access(person, change, dryRun: false), readBack: window.people.everything)
        guard let outcome else { return }
        if let failure = outcome.failure {
            refusal = failure
            return
        }
        window.closePeopleSheet()
    }
}

/// The household key granted to a member (GUI 10c, 63c): which metered
/// backends, a limit in tokens or estimated cost over a day, a week or a
/// month, previewed by `people access --cloud … --limit … --dry-run` (63h)
/// and granted by the same line; and a key not yet stored added from the
/// same sheet by `auth add --stdin`, the key on standard input and held
/// nowhere after (SwiftUI-free, ADR 0002).
@MainActor
@Observable
public final class KeyGrantViewModel {
    public let person: String
    /// The backends chosen.
    public private(set) var chosen: Set<String> = []
    /// `tokens` or `cost`.
    public var unit = "tokens"
    public var amount = ""
    public var period: UsagePeriod = .month
    public private(set) var preview: PersonPreview?
    public private(set) var refusal: String?
    private var asked: AccessChange?
    /// The provider a key is added for, and the key while it is typed: sent
    /// once on standard input, then cleared.
    public var provider = "openai"
    public var key = ""
    private weak var window: ServerWindowViewModel?

    /// The providers a key is stored for (`auth add`'s, as Settings offers them).
    public static let providers = ["anthropic", "openai", "google"]

    init(window: ServerWindowViewModel, person: String) {
        self.window = window
        self.person = person
    }

    func opened() async {
        guard let window else { return }
        if window.people.keys == nil { await window.people.readKeys() }
        if let member = window.people.list?.value?.person(person) {
            chosen = Set(member.cloud ?? [])
            if let limit = member.limit {
                unit = limit.unit
                amount = limit.amount.rounded() == limit.amount ? String(Int(limit.amount)) : String(limit.amount)
                period = UsagePeriod(rawValue: limit.period) ?? .month
            }
        }
    }

    /// The metered backends a grant may name.
    public var backends: [String] {
        let keys = window?.people.keys?.value?.backends.map(\.name) ?? []
        let billed = window?.people.usage?.value?.meteredBackends ?? []
        let held = window?.people.list?.value?.person(person)?.cloud ?? []
        return Array(Set(keys).union(billed).union(held)).sorted()
    }

    public func toggle(_ backend: String) {
        if chosen.contains(backend) { chosen.remove(backend) } else { chosen.insert(backend) }
        preview = nil
        refusal = nil
    }

    /// The limit as `--limit` takes it.
    public var limit: String? {
        let amount = amount.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !amount.isEmpty else { return nil }
        return "\(unit):\(amount)/\(period.rawValue)"
    }

    public var change: AccessChange {
        AccessChange(cloud: chosen.sorted(), limit: limit)
    }

    public func previewGrant() async {
        let change = change
        guard !change.cloud.isEmpty, let reader = window?.reader else { return }
        let read = await reader.previewAccess(person, change)
        guard change == self.change else { return }
        asked = change
        switch read {
        case .read(let preview):
            self.preview = preview
            refusal = nil
        case .older:
            preview = nil
            refusal = "This apogee doesn’t grant the household key yet: it arrives with apogee 0.2.4."
        case .failed(let words):
            preview = nil
            refusal = words
        }
    }

    public var canGrant: Bool { asked == change && preview != nil && refusal == nil }

    /// `people access NAME --cloud B --limit L`, read back.
    public func grant() async {
        guard canGrant, let window else { return }
        let outcome = await window.change(PeopleVerbs.access(person, change, dryRun: false), readBack: window.people.everything)
        guard let outcome else { return }
        if let failure = outcome.failure {
            refusal = failure
            return
        }
        forget()
        window.closePeopleSheet()
    }

    /// The key typed, stored on standard input: cleared from here before it
    /// is sent, and the stored keys read back. It is never shown again.
    public func addKey() async {
        let typed = key.trimmingCharacters(in: .whitespacesAndNewlines)
        key = ""
        guard !typed.isEmpty, Self.providers.contains(provider), let window else { return }
        let provider = provider
        await window.change(
            PeopleVerbs.addKey(provider), input: Data((typed + "\n").utf8), words: { $0.succeeded ? "\(provider) key saved. It won’t be shown again." : nil },
            readBack: window.people.everything)
    }

    /// The sheet closed: a key still typed dropped.
    func forget() {
        key = ""
    }
}
