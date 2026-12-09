import BusinessReads
import BusinessServer
import Foundation
import Observation

/// This Mac's `apogee`, as the window drives it: where it is, the version
/// line it printed, and an identity that changes when its file does (4k's
/// fingerprint), so what it offers is asked once per binary.
public struct LocalBinary: Sendable, Equatable {
    public let url: URL
    public let versionLine: String
    public let identity: String

    public init(url: URL, versionLine: String, identity: String) {
        self.url = url
        self.versionLine = versionLine
        self.identity = identity
    }
}

/// A change the window asks before making: Stop, Restart and Remove drop
/// whatever is connected; revoking drops a device (with its apps) or an app;
/// the mark lets a device administer (GUI 10d); removing a person revokes
/// their devices and apps, taking the household key away and forgetting
/// their standing answers narrow them (GUI 10c).
public enum ServerConfirm: Sendable, Equatable, Hashable, Identifiable {
    case stop, restart, uninstall
    case revokeDevice(String)
    case revokeApp(String)
    case markAdmin(String)
    case removePerson(String)
    case revokeGrant(String)
    case forgetGrants(String)

    public var id: String {
        switch self {
        case .stop: "stop"
        case .restart: "restart"
        case .uninstall: "uninstall"
        case .revokeDevice(let name): "revoke-device:" + name
        case .revokeApp(let name): "revoke-app:" + name
        case .markAdmin(let name): "mark:" + name
        case .removePerson(let name): "remove-person:" + name
        case .revokeGrant(let name): "revoke-grant:" + name
        case .forgetGrants(let name): "forget-grants:" + name
        }
    }
}

/// A sheet the window opens over itself (GUI 10d): the pairing sheet, an
/// app's scope, or a rename; since 10c a person added, a member's access
/// edited, and the household key granted.
public enum ServerSheet: Sendable, Equatable, Identifiable {
    case pair
    case scope(app: String)
    case rename(RenameSubject)
    case addPerson
    case access(person: String)
    case grant(person: String)

    public var id: String {
        switch self {
        case .pair: "pair"
        case .scope(let app): "scope:" + app
        case .rename(let subject): "rename:" + subject.id
        case .addPerson: "add-person"
        case .access(let person): "access:" + person
        case .grant(let person): "grant:" + person
        }
    }
}

/// What a rename renames: a paired device or a paired app, by its name; a
/// member, or the owner -- renamed as `owner` whatever they are called (GUI 10c).
public struct RenameSubject: Sendable, Equatable, Identifiable {
    public enum Kind: String, Sendable { case device, app, person, owner }

    public let kind: Kind
    public let name: String

    public init(_ kind: Kind, _ name: String) {
        self.kind = kind
        self.name = name
    }

    public var id: String { kind.rawValue + ":" + name }
}

/// The Apogee Server window (GUI 10b, drawn by 10a): a second window, offered
/// only on the Mac that serves, administering that Mac's server by driving
/// the local `apogee` over pipes -- reads and commands, as every place does,
/// through a runner over this Mac's process spawner alone, never a server's
/// connection and never the port. It holds no session.
///
/// Its route is its own (`ServerPlace`, remembered apart from the harness
/// window's); only the place in view polls, every two seconds while the
/// window is open and visible. Every change is the verb a person types --
/// `config set serve.<key>` and the service verbs -- queued behind one that
/// runs, never dropped, and read back after; Stop, Restart and Remove are
/// asked first. Against an older `apogee` each part says its fallback line,
/// naming the release that brings it, never an error.
///
/// SwiftUI-free (ADR 0002).
@MainActor
@Observable
public final class ServerWindowViewModel {
    /// The window's title.
    public let title = "Apogee Server"
    /// The place shown.
    public private(set) var route: ServerPlace
    /// Whether the local CLI says this Mac serves: what shows the way in.
    public private(set) var offered = false
    /// The offer went away while the window was open: it stays, and says so.
    public private(set) var offerGone = false
    /// The binary driven, once found.
    public private(set) var binary: LocalBinary?
    /// The reads, `nil` until made.
    public private(set) var status: ServerRead<ServeStatus>?
    public private(set) var service: ServerRead<ServeService>?
    public private(set) var settings: ServerRead<ServeSettings>?
    /// `serve`'s verbs, as the binary's completion answers them.
    public private(set) var verbs: Set<String> = []
    /// The last line a change left: its read-back, or the CLI's refusal in its words.
    public private(set) var said = ""
    /// The command running now, as a person types it.
    public private(set) var working: String?
    /// The change asked first, while its question stands.
    public var confirming: ServerConfirm?
    /// The sheet open over the window, if any (GUI 10d).
    public var sheet: ServerSheet?
    /// Devices and Apps (GUI 10d).
    public let devices: DevicesViewModel
    public let apps: AppsViewModel
    /// Activity and Audit (GUI 10e).
    public let activity: ActivityViewModel
    public let audit: AuditViewModel
    /// People (GUI 10c).
    public let people: PeopleViewModel
    /// The add sheet's, the access editor's and the grant sheet's view-models while each is open.
    public private(set) var addPerson: AddPersonViewModel?
    public private(set) var accessEditor: AccessEditorViewModel?
    public private(set) var keyGrant: KeyGrantViewModel?
    /// The pairing sheet's view-model while the sheet is open, and only then:
    /// the one place a code lives.
    public private(set) var pairing: PairingViewModel?
    /// The scope editor's while it is open.
    public private(set) var scopeEditor: ScopeEditorViewModel?
    /// The verbs of `devices` and `apps`, as the binary's completion answers them.
    public private(set) var familyVerbs: [String: Set<String>] = [:]
    /// Whether the window is open, and whether it can be seen.
    public private(set) var isOpen = false
    public private(set) var isVisible = true

    /// This Mac's binary, found on the build's channel: the composition's.
    public var locate: @MainActor () async -> LocalBinary? = { nil }
    /// Told the place shown, to remember it: the composition keeps it.
    public var remember: @MainActor (ServerPlace) -> Void = { _ in }

    let runner: any CommandRunning
    private let interval: Duration
    /// How often the pairing sheet reads back (the ticket's default: every second).
    let pairingInterval: Duration
    /// Now, for an expiry: the clock's, or a test's.
    let now: @Sendable () -> Date
    private var verbsOf: String?
    private var polling: Task<Void, Never>?
    private var lastChange: Task<Void, Never>?

    /// How often the place in view is read while the window can be seen: every two seconds.
    public static let pollInterval: Duration = .seconds(2)

    /// Over `runner`, which reaches this Mac's process spawner alone;
    /// `remembered` is the place it last showed, by name.
    public init(
        runner: any CommandRunning, remembered: String? = nil, interval: Duration = ServerWindowViewModel.pollInterval,
        pairingInterval: Duration = .seconds(1), now: @escaping @Sendable () -> Date = { Date() }
    ) {
        self.runner = runner
        self.interval = interval
        self.pairingInterval = pairingInterval
        self.now = now
        route = ServerPlace.remembered(remembered)
        devices = DevicesViewModel()
        apps = AppsViewModel()
        activity = ActivityViewModel()
        audit = AuditViewModel()
        people = PeopleViewModel()
        people.window = self
        devices.window = self
        apps.window = self
        activity.window = self
        audit.window = self
    }

    // MARK: - The offer

    /// Whether this Mac serves, read again: at launch after the harness's
    /// reads, when the app becomes active, and after every command. Silent:
    /// a binary without `serve status`, or one not found, offers nothing and
    /// says nothing.
    public func refreshOffer() async {
        guard let binary = await found() else {
            settle(offered: false)
            return
        }
        let offer = await ServerOffer.read(ServerReader(runner: runner, binary: binary.url))
        settle(offered: offer.serves)
        if !isOpen {
            status = offer.status
            service = offer.service ?? service
            settings = offer.settings ?? settings
        }
    }

    private func settle(offered: Bool) {
        if isOpen && self.offered && !offered { offerGone = true }
        if offered { offerGone = false }
        self.offered = offered
    }

    // MARK: - The window

    /// The window opened: read now, and poll while it is visible.
    public func opened() async {
        isOpen = true
        poll()
        await refresh()
    }

    /// The window closed: its polls end, and nothing else.
    public func closed() {
        isOpen = false
        offerGone = false
        polling?.cancel()
        polling = nil
        pairing?.stop()
    }

    /// The window seen or not -- minimized, or fully covered: only a visible
    /// window polls.
    public func visibility(_ visible: Bool) {
        isVisible = visible
        poll()
    }

    private func poll() {
        guard isOpen, isVisible else {
            polling?.cancel()
            polling = nil
            return
        }
        guard polling == nil else { return }
        polling = Task { [weak self] in
            while !Task.isCancelled {
                guard let interval = self?.interval else { return }
                try? await Task.sleep(for: interval)
                guard !Task.isCancelled, let self, self.isOpen, self.isVisible else { return }
                await self.read()
            }
        }
    }

    /// Goes to `place`, remembered for the next time the window opens.
    public func go(_ place: ServerPlace) {
        guard place != route else { return }
        route = place
        remember(place)
        Task { await read() }
    }

    /// A key pressed while this window is the key window.
    public func perform(_ binding: ServerKeyBinding) {
        go(binding.place)
    }

    /// The place shown read again -- and what the binary offers, once per
    /// binary.
    public func refresh() async {
        guard let binary = await found() else {
            status = .failed(Self.notFound)
            return
        }
        if verbsOf != binary.identity {
            let reader = ServerReader(runner: runner, binary: binary.url)
            verbs = await reader.verbs(of: "serve")
            var families: [String: Set<String>] = [:]
            for family in ["devices", "apps", "people"] {
                families[family] = await reader.verbs(of: family)
            }
            familyVerbs = families
            verbsOf = binary.identity
        }
        await read()
    }

    /// The place in view read: Server's, Devices', Apps', Activity's, Audit's or People's.
    func read() async {
        switch route {
        case .server: await readServer()
        case .devices: await devices.read()
        case .apps: await apps.read()
        case .activity: await activity.read()
        case .audit: await audit.read()
        case .people: await people.read()
        }
    }

    /// Whether the binary's `family` offers `verb`; an unanswered completion
    /// assumes it does, and its read says otherwise.
    func offers(_ family: String, _ verb: String) -> Bool {
        let words = familyVerbs[family] ?? []
        return words.isEmpty || words.contains(verb)
    }

    /// The reader over the binary found, if one was.
    var reader: ServerReader? {
        binary.map { ServerReader(runner: runner, binary: $0.url) }
    }

    /// The Server place's reads: the status, the service and how clients connect.
    private func readServer() async {
        guard let binary else { return }
        let reader = ServerReader(runner: runner, binary: binary.url)
        status = await reader.status()
        if status == .older {
            service = .older
            settings = .older
            return
        }
        service = hasService ? await reader.service() : .older
        settings = await reader.settings()
    }

    func found() async -> LocalBinary? {
        if let located = await locate() { binary = located }
        return binary
    }

    static let notFound = "This Mac's apogee wasn't found, so its server can't be read."

    // MARK: - Changes

    /// Whether the binary has 62d's service verbs.
    public var hasService: Bool { verbs.isEmpty || verbs.contains("service") }
    /// Whether the binary has 62e's activity; an unanswered completion
    /// assumes it does, and its read says otherwise.
    public var hasActivity: Bool { verbs.isEmpty || verbs.contains("activity") }
    /// Whether the binary has 62b's reload.
    public var hasReload: Bool { verbs.contains("reload") }

    /// `config set serve.<key> <value>`, read back: said applied now, owed a
    /// restart or held by a flag where the binary reloads, and applying when
    /// the server restarts where it does not.
    public func set(_ key: ServeKey, to value: String) async {
        let value = value.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !value.isEmpty, settings?.value?.value(key) != value else { return }
        await change(ServerVerbs.set(key, to: value)) { [weak self] outcome in
            guard outcome.succeeded else { return nil }
            return self?.applied(key, value)
        }
    }

    /// Install as a background service, Start and Reload: asked of nobody,
    /// since they drop no one.
    public func install() async { await change(ServerVerbs.install) }
    public func start() async { await change(ServerVerbs.start) }
    public func reload() async {
        await change(ServerVerbs.reload) { [weak self] _ in
            self?.status?.value?.server?.lastReload?.line
        }
    }

    /// Asks before Stop, Restart or Remove.
    public func ask(_ kind: ServerConfirm) {
        confirming = kind
    }

    /// The question answered with `answer`, the one its dialog was built
    /// with (GUI M20): its verb, then the reads.
    public func confirm(_ answer: ServerConfirm) async {
        if confirming == answer { confirming = nil }
        switch answer {
        case .stop: await change(ServerVerbs.stop)
        case .restart: await change(ServerVerbs.restart)
        case .uninstall: await change(ServerVerbs.uninstall)
        case .revokeDevice(let name): await change(ServerVerbs.revokeDevice(name), readBack: devicesAndApps)
        case .revokeApp(let name): await change(ServerVerbs.revokeApp(name), readBack: devicesAndApps)
        case .markAdmin(let name): await change(ServerVerbs.mark(name, on: true), readBack: devicesAndApps)
        case .removePerson(let name):
            await change(PeopleVerbs.remove(name), readBack: { [weak self] in await self?.people.removed(name) })
        case .revokeGrant(let name):
            await change(PeopleVerbs.access(name, AccessChange(noCloud: true), dryRun: false), readBack: people.everything)
        case .forgetGrants(let name):
            await change(PeopleVerbs.forgetGrants(name), readBack: people.everything)
        }
    }

    /// Devices and Apps read back after a change to either: a device's
    /// revoke takes its apps, a rename names them anew.
    var devicesAndApps: @MainActor () async -> Void {
        { [weak self] in
            await self?.devices.read()
            await self?.apps.read()
        }
    }

    // MARK: - Sheets (GUI 10d)

    /// The pairing sheet opened: a code minted, in its turn -- for `person`
    /// where one is named (63a's `--for`, GUI 10c) -- read back every second
    /// until it is redeemed, ended or expired.
    public func openPairing(for person: String? = nil) async {
        guard pairing == nil else { return }
        let sheet = PairingViewModel(window: self, person: person)
        pairing = sheet
        self.sheet = .pair
        await sheet.start()
    }

    /// The pairing sheet closed: a code still waiting is withdrawn -- nobody
    /// can see it again -- and the sheet's view-model, the code with it, dropped.
    public func closePairing() async {
        guard let sheet = pairing else { return }
        pairing = nil
        if self.sheet == .pair { self.sheet = nil }
        await sheet.close()
        await devicesAndApps()
        if route == .people { await people.everything() }
    }

    /// An app's scope beside what it asked for, open for editing.
    public func openScope(_ app: String) {
        scopeEditor = ScopeEditorViewModel(window: self, app: app)
        sheet = .scope(app: app)
        // Its ceiling is its person's access (GUI 10c): the list read where People has not.
        if people.list == nil, offers("people", "list") { Task { await people.readList() } }
    }

    public func closeScope() {
        scopeEditor = nil
        if case .scope = sheet { sheet = nil }
    }

    /// Rename asked for `subject`: its sheet.
    public func askRename(_ subject: RenameSubject) {
        sheet = .rename(subject)
    }

    /// The rename sheet answered with `subject`, the one it was opened for, and
    /// `new`: `devices rename` or `apps rename`, read back. An empty or
    /// unchanged name runs nothing.
    public func rename(_ subject: RenameSubject, to new: String) async {
        if sheet == .rename(subject) { sheet = nil }
        let new = new.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !new.isEmpty, new != subject.name else { return }
        switch subject.kind {
        case .device: await change(ServerVerbs.renameDevice(subject.name, to: new), readBack: devicesAndApps)
        case .app: await change(ServerVerbs.renameApp(subject.name, to: new), readBack: devicesAndApps)
        case .person, .owner:
            let outcome = await change(
                PeopleVerbs.rename(subject.kind == .owner ? "owner" : subject.name, to: new), readBack: people.everything)
            if outcome?.succeeded == true, people.chosen == subject.name { people.chosen = new }
        }
    }

    // MARK: - People's sheets (GUI 10c)

    /// Add a person: the name and preset sheet, previewed before it writes.
    public func openAddPerson() {
        addPerson = AddPersonViewModel(window: self)
        sheet = .addPerson
    }

    /// A member's access, edited part by part and applied as one `people access`.
    public func openAccess(_ person: String) async {
        let editor = AccessEditorViewModel(window: self, person: person)
        accessEditor = editor
        sheet = .access(person: person)
        await editor.opened()
    }

    /// The household key granted to a member, with its limit.
    public func openGrant(_ person: String) async {
        let grant = KeyGrantViewModel(window: self, person: person)
        keyGrant = grant
        sheet = .grant(person: person)
        await grant.opened()
    }

    /// People's sheets closed: each one's view-model dropped -- a key typed
    /// in the grant sheet with it.
    public func closePeopleSheet() {
        addPerson = nil
        accessEditor = nil
        keyGrant?.forget()
        keyGrant = nil
        switch sheet {
        case .addPerson, .access, .grant: sheet = nil
        default: break
        }
    }

    /// Any sheet dismissed by the window (Escape, or its close): each closes as its own button does.
    public func dismissSheet() async {
        switch sheet {
        case .pair: await closePairing()
        case .scope: closeScope()
        case .addPerson, .access, .grant: closePeopleSheet()
        case .rename, nil: sheet = nil
        }
    }

    /// Whether a change runs, or waits its turn: what quit lets finish.
    public var changing: Bool { lastChange != nil }

    /// Every change made so far, finished: what quit waits on, within its bound.
    public func finishChanges() async {
        await lastChange?.value
    }

    /// One change, in its turn: run, everything read back, the offer read
    /// again, and its line said -- `words`' when it has one, else what the
    /// command printed last, else that it is done; a failure in the CLI's words.
    /// Its outcome is handed back (GUI 10c), `nil` when no binary was found;
    /// `input` goes to the command's standard input -- a key, held nowhere.
    @discardableResult
    func change(
        _ arguments: [String], input: Data? = nil, words: (@MainActor (CommandOutcome) -> String?)? = nil,
        readBack: (@MainActor () async -> Void)? = nil
    ) async -> CommandOutcome? {
        await inTurn { [weak self] in
            await self?.made(arguments, input: input, words: words, readBack: readBack)
        }
    }

    /// `body` run in its turn, behind every change already asked: the one
    /// queue a change, a code's minting and its withdrawal wait in.
    func inTurn<Value: Sendable>(_ body: @escaping @MainActor () async -> Value) async -> Value {
        let before = lastChange
        let turn = Task { @MainActor in
            await before?.value
            return await body()
        }
        let done = Task { @MainActor in _ = await turn.value }
        lastChange = done
        let value = await turn.value
        if lastChange == done { lastChange = nil }
        return value
    }

    private func made(
        _ arguments: [String], input: Data?, words: (@MainActor (CommandOutcome) -> String?)?,
        readBack: (@MainActor () async -> Void)?
    ) async -> CommandOutcome? {
        guard let binary = await found() else {
            said = Self.notFound
            return nil
        }
        working = "apogee " + Argv.shown(arguments)
        let outcome =
            input == nil
            ? await runner.command(binary: binary.url, arguments) : await runner.command(binary: binary.url, arguments, input: input)
        working = nil
        if let readBack { await readBack() } else { await read() }
        await refreshOffer()
        if let failure = outcome.failure {
            said = "That didn't work: \(failure)"
        } else if let line = words?(outcome) {
            said = line
        } else if case .done(let stdout) = outcome, let last = stdout.split(whereSeparator: \.isNewline).last {
            said = String(last)
        } else {
            said = "apogee \(Argv.shown(arguments)): done."
        }
        return outcome
    }

    /// What a `serve.*` change did, read back from the status after it.
    func applied(_ key: ServeKey, _ value: String) -> String {
        let set = "\(key.path) is \(value)"
        guard let server = status?.value?.server, server.isRunning else {
            return "\(set): it applies when the server starts"
        }
        guard server.drift != nil else { return "\(set): it applies when the server restarts" }
        guard let drift = server.drift(of: key.path) else { return "\(set): applied now" }
        switch drift.status {
        case "restart": return "\(set): it needs a restart" + (drift.why.map { " -- \($0)" } ?? "")
        case "held_by_flag": return "\(set): held by a flag the server was started with" + (drift.why.map { " -- \($0)" } ?? "")
        default: return "\(set): it applies at the next reload"
        }
    }
}
