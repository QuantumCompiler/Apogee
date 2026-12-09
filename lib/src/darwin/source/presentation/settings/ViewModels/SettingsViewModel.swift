import BusinessJobs
import BusinessReads
import DataPreferences
import Foundation
import InfrastructureProcess
import Observation
import PresentationShell

/// Settings: General, Appearance, Backends & keys, Video & voice,
/// Permissions, Xcode -- each over the verbs a person types, each change read
/// back.
///
/// SwiftUI-free (ADR 0002). **A key never touches the app's state**: it is
/// written to `auth add`'s standard input and dropped -- no property, no
/// preference, no log holds it (the CLI's secrets law, kept here too).
@MainActor
@Observable
public final class SettingsViewModel {
    public enum Pane: String, CaseIterable, Identifiable, Sendable {
        case general
        /// This Mac and the paired servers (GUI 7a): second, after General.
        case connections
        case appearance
        case backends
        case media
        case permissions
        /// The folders this Mac offers its paired servers (GUI 7b): listed
        /// only while a server is paired or a grant is held.
        case thisMac
        /// Apogee and Xcode (GUI 5a): `check`'s Xcode rows, Xcode's tools for
        /// Apogee's agents, and the fields Xcode's Add an Agent takes. Always
        /// listed, last: how a person finds the route.
        case xcode

        public var id: String { rawValue }

        public var title: String {
            switch self {
            case .general: "General"
            case .connections: "Connections"
            case .appearance: "Appearance"
            case .backends: "Backends & keys"
            case .media: "Video & voice"
            case .permissions: "Permissions"
            case .thisMac: "This Mac"
            case .xcode: "Xcode"
            }
        }

        public var symbol: String {
            switch self {
            case .general: "gearshape"
            case .connections: "network"
            case .appearance: "paintpalette"
            case .backends: "key"
            case .media: "film"
            case .permissions: "hand.raised"
            case .thisMac: "laptopcomputer"
            case .xcode: "hammer"
            }
        }
    }

    /// One row of `check --output-format json`.
    public struct CheckRow: Equatable, Sendable, Identifiable {
        public let section: String
        public let name: String
        /// `ok`, `warn`, `fail`, `skipped`.
        public let status: String
        public let detail: String
        public let remedy: String?
        public var id: String { section + "/" + name }
    }

    /// One provider as `providers scan` found it.
    public struct Provider: Equatable, Sendable, Identifiable {
        public let provider: String
        public let label: String
        public let tier: String
        /// What the scan says of its backend: `not registered` for one it
        /// would register, `backend: <names>` for one registered, empty for
        /// one it would not offer.
        public let backend: String
        /// The backend type it registers as: `claude-cli`, `ollama-cli`, ….
        public let type: String
        public var id: String { provider }

        public init(provider: String, label: String, tier: String, backend: String, type: String = "") {
            self.provider = provider
            self.label = label
            self.tier = tier
            self.backend = backend
            self.type = type
        }

        /// Whether the scan offers it for registering: detected, with no
        /// backend yet -- the CLI's own `not registered` (`providers_cmd.cpp`).
        public var registers: Bool { backend == "not registered" && !type.isEmpty }

        /// Whether a backend of its type runs only with a model named: the
        /// Ollama CLI's (the CLI's provider table, `needs_model`).
        public var needsModel: Bool { type == "ollama-cli" }

        /// What registering it runs on a binary before the CLI's M33, as a
        /// person types it: the entry the TUI's `r` writes -- named for the
        /// provider, of its type -- through the binary's own `config
        /// add-backend`, the model where its type needs one.
        public func registration(model: String = "") -> [String] {
            let model = model.trimmingCharacters(in: .whitespaces)
            return Argv.line(["config", "add-backend"], options: [.value("--type", type)] + (model.isEmpty ? [] : [.value("--model", model)]), names: [provider])
        }
    }

    /// A backend's recorded consent for its vendor to run tools of its own
    /// (the CLI's 47a `server_tools`), as `config get` reads it (55g).
    public enum ServerToolsConsent: Equatable, Sendable {
        /// The tools consented to, in order; none when the list is empty.
        case consented([String])
        /// This apogee could not read it, in its own words -- a binary before
        /// the CLI's 55g has no such key.
        case unreadable(String)
    }

    public var pane: Pane = .general
    public private(set) var binary: String?
    public private(set) var version: String?
    public private(set) var backends: [ModelRow] = []
    /// The providers with a key stored (`auth list`): names only, never keys.
    public private(set) var keyed: Set<String> = []
    public private(set) var providers: [Provider] = []
    /// Each vendor backend's `server_tools`, by its name (GUI 4k): only an
    /// anthropic, openai or google entry holds one.
    public private(set) var serverTools: [String: ServerToolsConsent] = [:]
    /// The provider whose registering waits on the person's word.
    public var registering: Provider?
    /// What a change said, every line as the CLI said it, under the app's
    /// line for what was done.
    public struct Said: Equatable, Sendable {
        public let title: String
        public let lines: [String]

        /// `said`, every line as printed, where it says a role the CLI moved
        /// on the person's behalf (`RoleChange`, the CLI's M33): `config
        /// add-backend` setting the default when none was. `nil` where it
        /// says none -- a binary before M33 -- whose toast says it.
        static func movingRoles(title: String, said: String) -> Said? {
            guard !RoleChange.said(in: said).isEmpty else { return nil }
            return Said(title: title, lines: said.split(whereSeparator: \.isNewline).map(String.init))
        }
    }
    /// What the last registration said where it said more than one line --
    /// the default it set, the roster it fetched, why nothing was written
    /// (the CLI's M33) -- until dismissed; a one-line registration is its
    /// toast alone (GUI M16).
    public private(set) var registered: Said?
    /// The hosts `fetch_url` reaches without asking, as `config get
    /// tools.allowed_hosts` reads them on a binary that has the read (the
    /// CLI's M33, GUI M16); `nil` where it hasn't -- a binary before M33, or
    /// one that hasn't said -- whose list is written blind, each change's
    /// own words its confirmation, as before.
    public private(set) var allowedHosts: [String]?
    /// Why a binary dated for the read couldn't read them, in the CLI's
    /// words: the form falls back to today's, saying so.
    public private(set) var allowedHostsUnread: String?
    public private(set) var checks: [CheckRow] = []
    public private(set) var checkSummary: String?
    /// Whether `check` printed its document yet: until it has, nothing is
    /// said of what it holds (the Xcode pane's rows among it).
    public private(set) var checkRead = false
    /// What Health draws of `check`, in order: what fails, what to look at,
    /// then each row skipped with what brings it -- an optional ability not
    /// set up, its remedy the command (GUI 4f; the captions' `ffmpeg-full`
    /// among them, the CLI's 52e). A passing row, and a skipped one naming
    /// nothing to do, is not drawn.
    public var healthRows: [CheckRow] {
        checks.filter { $0.status == "fail" } + checks.filter { $0.status == "warn" }
            + checks.filter { $0.status == "skipped" && $0.remedy != nil }
    }
    /// Each tool's gate level, as `config get permissions` says it.
    public private(set) var permissions: [(tool: String, level: String)] = []
    public private(set) var pipelines: [String] = []
    /// Config values read through `config get`: absent is the default.
    public private(set) var webSearch: String?
    public private(set) var recall: String?
    /// The change running now, its line as a person types it (`Argv.shown`,
    /// GUI M23); a change made meanwhile waits its turn (GUI 6c).
    public private(set) var working: String?
    /// A long fix running now: `check --fix`, `bootstrap`.
    public private(set) var fixing: JobProgress?
    public private(set) var failure: String?
    /// The main window's toast, which the composition sets: where a line
    /// goes while the Settings window is not the active one (`tell`, GUI
    /// M19).
    public var say: (@MainActor (String) -> Void)?
    /// The install another place runs now, as the children registry labels
    /// it, or `nil`: `bootstrap` runs `train setup`, so it starts only when
    /// none does -- one install into the one environment at a time (4f,
    /// 6c). `check --fix` installs nothing and never asks.
    public var installElsewhere: @MainActor () -> String? = { nil }
    /// Whether the build has the CLI's 52e: `config set` and `chats recall --forget`.
    public var hasTrack52: @MainActor () -> Bool = { false }
    /// Whether the binary has said what it can do -- its vocabulary read at
    /// launch, or a session's word (GUI 4k). Until it has, Settings asserts
    /// nothing of what it lacks.
    public var capabilitiesKnown: @MainActor () -> Bool = { false }
    /// Asks the binary again when its file changed since it was asked: run
    /// before every read, so the panes follow the binary that runs now.
    public var checkCapabilities: @MainActor () async -> Void = {}
    /// What recall holds, as `chats recall` says it, on a build with 52e;
    /// `nil` unread or on one without.
    public private(set) var recallHolds: String?
    /// The summaries themselves, where the binary lists them (the CLI's
    /// M31): what Forget erases, named in its question. `nil` read as text.
    public private(set) var recallListing: RecallListing?
    /// Why the last read of what recall holds failed, in the CLI's words:
    /// Forget's question says so in place of an earlier read's (GUI 6b).
    public private(set) var recallUnread: String?
    /// Forgetting recall waits on the person's word, its holdings shown.
    public var forgetting = false
    /// The binary's vocabulary date, as the app read it at launch
    /// (`__machine-schema`, the session library's): from the CLI's M31 what
    /// recall holds is asked as its document first (GUI M15).
    public var vocabulary: @MainActor () -> String? = { nil }

    public let theme: ThemeSettings
    /// The Xcode pane's reads and changes (GUI 5a), its `check` rows this
    /// view-model's own.
    public let xcode: XcodeSettings
    /// Settings › Connections (GUI 7a), handed in by the composition; `nil`
    /// where nothing was (a preview of another pane).
    public private(set) var connections: ConnectionsSettings?
    /// Settings › This Mac (GUI 7b), handed in by the composition; `nil`
    /// where nothing was.
    public private(set) var thisMac: ThisMacSettings?
    private let runner: any CommandRunning
    private let starter: any JobStarting
    private let preferences: Preferences
    private var binaryURL: URL?
    /// The running fix, for Stop (GUI 6c).
    private var fixJob: (any JobRunning)?
    /// The change made last: the next one waits for it (GUI 6c).
    private var lastChange: Task<Void, Never>?

    public static let keyProviders = ["anthropic", "openai", "google"]

    /// A key provider's name as its company writes it; any other, as the CLI
    /// says it.
    public static func providerName(_ provider: String) -> String {
        ["anthropic": "Anthropic", "openai": "OpenAI", "google": "Google"][provider] ?? provider
    }
    public static let levels = ["ask", "allow", "deny"]

    public init(runner: any CommandRunning, starter: any JobStarting, preferences: Preferences) {
        self.runner = runner
        self.starter = starter
        self.preferences = preferences
        theme = ThemeSettings(preferences: preferences)
        xcode = XcodeSettings(runner: runner)
        binaryOverride = preferences.binaryOverride?.path
        xcode.checkRows = { [weak self] in self?.checkRead == true ? self?.checks : nil }
        xcode.rereadCheck = { [weak self] in await self?.rereadCheck() }
        xcode.say = { [weak self] in self?.tell($0) }
    }

    /// Hands in the Connections pane's view-model; its lines are this
    /// window's, as every pane's.
    public func attach(_ connections: ConnectionsSettings) {
        self.connections = connections
        connections.say = { [weak self] in self?.tell($0) }
        connections.reloaded = { [weak self] in self?.thisMac?.reload() }
    }

    /// Hands in the This Mac pane's view-model; its lines are this window's.
    public func attach(_ thisMac: ThisMacSettings) {
        self.thisMac = thisMac
        thisMac.say = { [weak self] in self?.tell($0) }
    }

    /// The panes Settings lists: every one, but This Mac only while a server
    /// is paired or a grant is held (GUI 7b) -- with no server configured,
    /// Settings is as it was.
    public var panes: [Pane] {
        Pane.allCases.filter { $0 != .thisMac || thisMac?.listed == true }
    }

    /// The server in use, by name, while one is: the key rows say a key is
    /// this Mac's alone for now (7c carries them).
    public var serverInUse: String? { connections?.serverInUse }

    /// Where the panes over the CLI read and write (GUI 7c): the binary
    /// handed in is the connection, a server's handle while one is in use.
    public var reach: Reach { Reach(binary: binaryURL) }

    /// The line under a pane's title naming whose settings it shows, for the
    /// panes over `config`, `check`, `providers`, `auth` and `bootstrap`
    /// while a server is in use; nil for the app's own panes and on This Mac.
    public func owner(of pane: Pane) -> String? {
        guard reach.onServer, [.backends, .media, .permissions].contains(pane) else { return nil }
        return "The server's settings" + (serverInUse.map { " -- \($0)" } ?? "") + ": read from it, and every change made there."
    }

    /// Why a pane, or a row in one, is not offered on a server (GUI 7c).
    /// Whether Remove reaches the keys the panes show: never this Mac's
    /// binary while a server is in use but not yet handed in.
    public var removesKeys: Bool { serverInUse == nil || reach.onServer }

    public var keyNote: NotOnServer? { reach.onServer ? NotOnServer(reason: NotOnServer.addKey) : nil }
    public var binaryNote: NotOnServer? { reach.onServer ? NotOnServer(reason: NotOnServer.binaryOverride) : nil }
    public var xcodeNote: NotOnServer? { reach.onServer ? NotOnServer(reason: NotOnServer.xcode) : nil }

    /// The binary this launch found, and -- when discovery passed the
    /// person's override over for it -- that override's path and why (4c).
    public func connect(binary: URL?, version: String?, skippedOverride: (path: String, reason: String)? = nil) async {
        binaryURL = binary
        self.binary = binary?.path
        self.version = version
        self.skippedOverride = skippedOverride
        xcode.use(binary: binary)
        await refresh()
    }

    // MARK: - General

    /// The binary the person points the app at; the next launch looks there first.
    public private(set) var binaryOverride: String?

    /// The override this launch's discovery passed over while another binary
    /// answered, and why: the app runs another binary than the one it was
    /// pointed at (4c). `nil` when the override was used or is unset.
    public private(set) var skippedOverride: (path: String, reason: String)?

    /// What General says of a passed-over override, beside the binary in use.
    public var skippedOverrideLine: String? {
        skippedOverride.map { skipped in
            let reason = skipped.reason.hasSuffix(".") ? String(skipped.reason.dropLast()) : skipped.reason
            return "Not using \(skipped.path): \(reason). This launch runs the one above."
        }
    }

    /// The override chosen since this launch looked -- neither the binary in
    /// use nor the one it passed over -- which the next launch tries first.
    public var pendingOverride: String? {
        guard let binaryOverride, binaryOverride != binary, binaryOverride != skippedOverride?.path else { return nil }
        return binaryOverride
    }

    public func setBinaryOverride(_ url: URL?) {
        preferences.binaryOverride = url
        binaryOverride = url?.path
        tell(url == nil ? "The app looks for apogee where it is installed, from its next launch" : "The app uses \(url!.path) from its next launch")
    }

    // MARK: - General: the children's PATH (M6)

    /// The `PATH` the app's sessions -- and every other child it starts -- run
    /// with, and where it came from: the person's login shell, or the
    /// fallback. Read only; `nil` until it is known.
    public private(set) var childPath: ShellPath.Resolution?

    /// Where it is learned: the composition hands in the app's resolver,
    /// whose answer waits at most for the shell's deadline.
    public var childPathSource: @MainActor () async -> ShellPath.Resolution? = { nil }

    /// Learns it -- at once once the shell has answered, else when it does.
    /// Apart from `refresh`, so no read of the binary waits on the shell.
    public func readChildPath() async {
        childPath = await childPathSource()
    }

    /// Its directories, in order; none until it is known.
    public var childPathDirectories: [String] { childPath?.directories ?? [] }

    /// Whether the person's login shell gave it.
    public var childPathFromShell: Bool { childPath?.source == .shell }

    /// Where it came from, in a sentence; `nil` until it is known.
    public var childPathOrigin: String? {
        guard let childPath else { return nil }
        switch childPath.source {
        case .shell:
            return "From your login shell, \(childPath.shell), as your terminal has it."
        case .fallback:
            let wellKnown = ShellPath.wellKnownDirectories
            let added = wellKnown.dropLast().joined(separator: ", ") + " and " + (wellKnown.last ?? "")
            return "Your login shell, \(childPath.shell), \(childPath.reason ?? "didn't answer"), so this is \(added), then the PATH the app started with."
        }
    }

    // MARK: - Reading

    /// Every pane's reads, again.
    public func refresh() async {
        thisMac?.reload()
        guard let binary = binaryURL else {
            failure = "Apogee isn't installed, so there are no settings to read."
            return
        }
        failure = nil
        await checkCapabilities()
        if let list = await runner.read(binary: binary, ["models", "list"]).document {
            let rows = ModelRow.list(from: list)
            // The configured backends: a roster's models (`<backend>:<id>`,
            // "built in" or "roster") are a backend's choices, not entries.
            // Every entry whatever its MLX kind: the pane shows backends and
            // offers none to chat with (M4).
            backends = rows.filter {
                !$0.isStored && $0.format != "pipeline" && $0.format != "voice" && !Self.rosterSources.contains($0.source)
            }
            pipelines = rows.filter { $0.format == "pipeline" }.map(\.name)
        }
        await readServerTools(binary)
        if let auth = await runner.read(binary: binary, ["auth", "list"]).document {
            keyed = Set((auth.entries ?? []).compactMap { $0["provider"]?.stringValue })
        }
        if let scan = await runner.read(binary: binary, ["providers", "scan"]).document {
            providers = (scan.entries ?? []).compactMap { p in
                guard let id = p["provider"]?.stringValue else { return nil }
                return Provider(
                    provider: id, label: p["label"]?.stringValue ?? id, tier: p["tier"]?.stringValue ?? "",
                    backend: p["backend"]?.stringValue ?? "", type: p["type"]?.stringValue ?? "")
            }
        }
        await readCheck(binary)
        if case .done(let text) = await runner.command(binary: binary, ["config", "get", "permissions"]) {
            permissions = Self.levels(in: text)
        }
        webSearch = await value(binary, "tools.search.url")
        recall = await value(binary, "memory.recall")
        await readAllowedHosts(binary)
        await readRecallHolds(binary)
    }

    /// The allowed hosts: `config get tools.allowed_hosts`, one a line, on a
    /// binary dated for the CLI's M33 -- an empty list none, never unread.
    /// A binary before it isn't asked: its list has no read, and is written
    /// blind as before. A dated binary that refuses the key falls back to
    /// that form, its words kept (GUI M16).
    private func readAllowedHosts(_ binary: URL) async {
        guard ConfigVerbs.has(vocabulary: vocabulary()) else {
            allowedHosts = nil
            allowedHostsUnread = nil
            return
        }
        switch await runner.command(binary: binary, Argv.line(["config", "get"], names: [AllowedHosts.key])) {
        case .done(let text):
            allowedHosts = AllowedHosts.list(text)
            allowedHostsUnread = nil
        case let other:
            allowedHosts = nil
            allowedHostsUnread = other.failure ?? "it could not be read"
        }
    }

    /// The provenance `models list` gives a roster's rows.
    static let rosterSources: Set<String> = ["built in", "roster"]

    /// Each vendor backend's consent: `config get backends.<name>.server_tools`,
    /// one tool a line, none when unset (the CLI's 55g). A binary that
    /// refuses the key says so in its words, never read as "none".
    private func readServerTools(_ binary: URL) async {
        var read: [String: ServerToolsConsent] = [:]
        for row in backends where ServerTools.held(by: row.backendType) {
            switch await runner.command(binary: binary, Argv.line(["config", "get"], names: [ServerTools.key(of: row.backend)])) {
            case .done(let text): read[row.backend] = .consented(ServerTools.list(text))
            case let other: read[row.backend] = .unreadable(other.failure ?? "it could not be read")
            }
        }
        serverTools = read
    }

    /// What a backend's row says of its vendor-run tools; `nil` for a type
    /// whose vendor runs none.
    public func serverToolsLine(_ row: ModelRow) -> String? {
        guard ServerTools.held(by: row.backendType) else { return nil }
        switch serverTools[row.backend] {
        case .consented(let tools)?:
            return tools.isEmpty
                ? "Vendor-run tools: none consented"
                : "Vendor-run tools consented: \(tools.joined(separator: ", ")) -- the vendor runs them under your key"
        case .unreadable(let reason)?:
            return "Vendor-run tools: this apogee can't read them -- \(reason)"
        case nil:
            return nil
        }
    }

    /// `chats recall` -- what recall holds -- on a build with 52e: its
    /// listing on a binary dated for the CLI's M31 (the summaries themselves,
    /// and the count line said from them), else the count line the text
    /// prints -- the text too where the binary refuses the flag (GUI M15).
    private func readRecallHolds(_ binary: URL) async {
        guard hasTrack52() else {
            recallHolds = nil
            recallListing = nil
            recallUnread = nil
            return
        }
        let asks = ProseReads.asksDocuments(vocabulary: vocabulary())
        switch await runner.documentOrText(binary: binary, ["chats", "recall"], asksDocument: asks, RecallListing.init(document:)) {
        case .document(let listing):
            recallListing = listing
            recallHolds = listing.countLine
            recallUnread = nil
        case .text(let text):
            recallListing = nil
            recallHolds = RecallListing.countLine(in: text)
            recallUnread = nil
        case .failed(let why):
            recallListing = nil
            recallHolds = nil
            recallUnread = why
        }
    }

    /// What Web search and Recall say under their values where the build
    /// can't set them here; `nil` where it can. Only a binary that has said
    /// what it can do is said to lack `config set` (GUI 4k).
    public var configSetHint: String? {
        if hasTrack52() { return nil }
        return capabilitiesKnown()
            ? "Read here, set in the config file: this apogee has no config set."
            : "Read here, set in the config file: this apogee hasn't said what it can do, so setting it here isn't offered."
    }

    private func readCheck(_ binary: URL) async {
        // check exits non-zero when a row fails; its document is what it printed.
        let outcome = await runner.report(binary: binary, ["check"])
        if let document = outcome.document {
            checks = (document.value["rows"]?.arrayValue ?? []).map { r in
                CheckRow(
                    section: r["section"]?.stringValue ?? "", name: r["name"]?.stringValue ?? "",
                    status: r["status"]?.stringValue ?? "", detail: r["detail"]?.stringValue ?? "",
                    remedy: r["remedy"]?.stringValue)
            }
            let failures = document.value["failures"]?.intValue ?? 0
            let warnings = document.value["warnings"]?.intValue ?? 0
            checkSummary = failures == 0 && warnings == 0 ? "Everything checks out" : "\(failures) failing, \(warnings) to look at"
            checkRead = true
        }
    }

    /// `check` alone, again: after the Xcode pane's change, so its rows and
    /// Health follow the config -- one read, not every pane's.
    func rereadCheck() async {
        guard let binary = binaryURL else { return }
        await readCheck(binary)
    }

    /// A config value, or `nil` when the config does not set it (the
    /// default): `config get` of an unset key prints an empty line and exits
    /// 0, so an empty answer is unset (GUI 6c), as a refusal is.
    private func value(_ binary: URL, _ key: String) async -> String? {
        if case .done(let text) = await runner.command(binary: binary, Argv.line(["config", "get"], names: [key])) {
            let value = text.trimmingCharacters(in: .whitespacesAndNewlines)
            return value.isEmpty ? nil : value
        }
        return nil
    }

    /// `write_file: ask` lines.
    static func levels(in text: String) -> [(tool: String, level: String)] {
        text.split(whereSeparator: \.isNewline).compactMap { line in
            let parts = line.split(separator: ":", maxSplits: 1).map { $0.trimmingCharacters(in: .whitespaces) }
            guard parts.count == 2, !parts[0].isEmpty else { return nil }
            return (parts[0], parts[1])
        }
    }

    // MARK: - Changing

    /// Stores a provider's key: `auth add --stdin -- <provider>`, the key on its
    /// standard input and nowhere else. The key is a parameter, used once and
    /// dropped: nothing here keeps it.
    public func addKey(_ key: String, for provider: String) async {
        // A key is never sent to a server: it is added at the server itself
        // (GUI 7c, `NotOnServer.addKey`).
        guard let binary = binaryURL, Self.keyProviders.contains(provider), keyNote == nil, serverInUse == nil else { return }
        let trimmed = key.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return }
        await change(
            binary, Self.addKeyArguments(provider), input: Data((trimmed + "\n").utf8),
            done: "\(provider) key saved. It won't be shown again.")
    }

    /// `auth add --stdin -- <provider>`: the provider after `--` (`Argv`,
    /// GUI M23), the key on standard input and never on the line.
    public static func addKeyArguments(_ provider: String) -> [String] {
        Argv.line(["auth", "add"], options: [.flag("--stdin")], names: [provider])
    }

    /// Removes a stored key: `auth clear -- <provider>` -- on a server, the
    /// server's key, through its command door (GUI 7c), refused there in its
    /// words where the device may not administer it.
    public func removeKey(for provider: String) async {
        guard let binary = binaryURL, removesKeys else { return }
        await change(binary, Argv.line(["auth", "clear"], names: [provider]), done: "\(provider) key removed")
    }

    /// `config set-permission -- <tool> <level>`.
    public func setPermission(_ tool: String, _ level: String) async {
        guard let binary = binaryURL else { return }
        await change(binary, Argv.line(["config", "set-permission"], names: [tool, level]), done: "\(tool): \(level)")
    }

    /// Allows a host: `config add-allowed-host -- <host>`, the typed host
    /// trimmed, its own words the confirmation, and the list read back where
    /// the binary reads it.
    public func allowHost(_ host: String) async {
        guard let binary = binaryURL, !host.trimmingCharacters(in: .whitespaces).isEmpty else { return }
        await change(binary, Argv.line(["config", "add-allowed-host"], names: [host.trimmingCharacters(in: .whitespaces)]), done: nil)
    }

    /// Removes a host: `config delete-allowed-host -- <host>`, the host as
    /// the list holds it, byte for byte -- never trimmed, so a listed one
    /// the CLI keeps with a space is the one removed (GUI M23).
    public func forbidHost(_ host: String) async {
        guard let binary = binaryURL, !host.trimmingCharacters(in: .whitespaces).isEmpty else { return }
        await change(binary, Argv.line(["config", "delete-allowed-host"], names: [host]), done: nil)
    }

    /// `config set-default-video -- <pipeline>`, or `off`.
    public func setDefaultVideo(_ pipeline: String?) async {
        guard let binary = binaryURL else { return }
        await change(binary, Argv.line(["config", "set-default-video"], names: [pipeline ?? "off"]), done: nil)
    }

    /// A plain config key (52e's `config set`): the web search address,
    /// recall. An empty value sets nothing (GUI 6c): `config set <key> ''`
    /// would clear the key with no word, and clearing stays a console
    /// command.
    public func setConfig(_ key: String, _ value: String) async {
        guard let binary = binaryURL, hasTrack52(), Self.canSet(value) else { return }
        await change(binary, Argv.line(["config", "set"], names: [key, value]), done: "\(key) is \(value)")
    }

    /// Whether `value` can be set: anything but empty or blank -- what the
    /// web search address's Set is offered for (GUI 6c).
    public static func canSet(_ value: String) -> Bool {
        !value.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    /// Forget's question: how many summaries go and which, named, where the
    /// binary lists them (GUI M15); the count line where it doesn't; that
    /// recall could not be read, where the read just failed -- in the words
    /// the Sessions inspector asks it in (GUI 6b).
    public var forgetMessage: String {
        RecallListing.forgetQuestion(listing: recallListing, countLine: recallHolds, unread: recallUnread)
    }

    /// Whether Forget has anything to erase: where the binary lists the
    /// summaries, only while it lists some (the CLI says "nothing to forget"
    /// otherwise).
    public var canForget: Bool { recallListing?.holdsAny ?? true }

    /// Asks before forgetting: what recall holds is read first, and shown
    /// -- and, where the listing says it holds nothing, nothing is asked.
    public func askToForget() async {
        guard let binary = binaryURL, hasTrack52() else { return }
        await readRecallHolds(binary)
        forgetting = canForget
    }

    /// Forgets every recalled summary once the person said yes -- 52e's
    /// `chats recall --forget --yes`: the CLI asks nothing on a pipe without
    /// `--yes`, and refuses (GUI 4k). Every transcript stays.
    public func forgetRecall() async {
        forgetting = false
        guard let binary = binaryURL, hasTrack52() else { return }
        await change(binary, ["chats", "recall", "--forget", "--yes"], done: nil)
    }

    /// Whether the binary registers one provider itself: `providers
    /// register` (the CLI's M33), on a binary whose vocabulary is dated
    /// 2026-10-26 or later -- the default taken (GUI M16). Before it, or on
    /// one that hasn't said, Register composes `config add-backend` as 4k did.
    public var registersOne: Bool { ConfigVerbs.has(vocabulary: vocabulary()) }

    /// What Register runs for `provider`, as the sheet shows it typed. On a
    /// binary that registers one provider, `providers register <id>`: the
    /// TUI's `r` itself -- its plan, the default set when none is, its
    /// roster fetched, all said -- and no key, which stays the CLI's own
    /// flows. A model named for a type that runs only with one (Ollama's)
    /// is the `config add-backend` the CLI names for it, since `providers
    /// register` takes none and picks Ollama's one model itself. On an
    /// older binary, `config add-backend` as before (4k).
    public func registration(for provider: Provider, model: String = "") -> [String] {
        let model = model.trimmingCharacters(in: .whitespaces)
        return registersOne && model.isEmpty ? Argv.line(["providers", "register"], names: [provider.provider]) : provider.registration(model: model)
    }

    /// Whether Register can run for `provider` with `model` named: a type
    /// that runs only with a model needs one named on an older binary; on
    /// one that registers one provider, the CLI picks Ollama's one model, or
    /// says it has several and which.
    public func canRegister(_ provider: Provider, model: String = "") -> Bool {
        !provider.needsModel || registersOne || !model.trimmingCharacters(in: .whitespaces).isEmpty
    }

    /// Registers one scanned provider once the person said yes -- what
    /// `registration(for:model:)` names -- read back by the scan, the CLI's
    /// words said: `providers register`'s document, its first line the toast
    /// and every line kept where it said more (`registered`); `config
    /// add-backend`'s output, its last line the toast and every line kept
    /// where it says a role the CLI moved (the CLI's M33).
    /// A registration made while a change runs waits its turn, as a change
    /// does (GUI 6c).
    public func register(_ provider: Provider, model: String = "") async {
        registering = nil
        guard let binary = binaryURL, provider.registers, canRegister(provider, model: model) else { return }
        registered = nil
        let arguments = registration(for: provider, model: model)
        let title = "Registered \(provider.provider)"
        guard arguments.first == "providers" else {
            if let stdout = await change(binary, arguments, done: nil) {
                registered = Said.movingRoles(title: title, said: stdout)
            }
            return
        }
        await inTurn { [weak self] in await self?.registerOne(binary, arguments, title: title) }
    }

    /// `providers register <id>`, read as its document, the pane read back.
    private func registerOne(_ binary: URL, _ arguments: [String], title: String) async {
        working = Argv.shown(arguments)
        let outcome = await runner.read(binary: binary, arguments)
        working = nil
        await refresh()
        guard let document = outcome.document, let done = ProviderRegistration(document: document) else {
            let failure = outcome.failure ?? "apogee printed no registration"
            self.failure = failure
            tell("That didn't work: \(failure)")
            return
        }
        failure = nil
        registered = done.lines.count > 1 ? Said(title: title, lines: done.lines) : nil
        tell(done.lines.first ?? title)
    }

    /// Takes the last registration's words away, once read.
    public func dismissRegistered() {
        registered = nil
    }

    /// Runs a change and reads every pane back, its result said; what it
    /// printed, when it succeeded. A change made while another runs is
    /// queued and made once the one before it has ended, with its own toast
    /// and read-back -- never dropped (GUI 6c): a permission set straight
    /// after another is set too.
    @discardableResult
    private func change(_ binary: URL, _ arguments: [String], input: Data? = nil, done: String?) async -> String? {
        await inTurn { [weak self] in await self?.made(binary, arguments, input: input, done: done) ?? nil }
    }

    /// Runs `body` once every change made before it has ended: the changes,
    /// one after another, in the order they were made (GUI 6c).
    private func inTurn<Result: Sendable>(_ body: @escaping @MainActor () async -> Result) async -> Result {
        let before = lastChange
        let turn = Task { @MainActor in
            await before?.value
            return await body()
        }
        lastChange = Task { _ = await turn.value }
        return await turn.value
    }

    /// One change, made: `change`'s, in its turn.
    private func made(_ binary: URL, _ arguments: [String], input: Data?, done: String?) async -> String? {
        working = Argv.shown(arguments)
        let outcome = await runner.command(binary: binary, arguments, input: input)
        working = nil
        await refresh()
        if let failure = outcome.failure {
            self.failure = failure
            tell("That didn't work: \(failure)")
            return nil
        } else if let done {
            tell(done)
        } else if case .done(let stdout) = outcome {
            tell(stdout.split(separator: "\n").last.map(String.init) ?? "Done")
        }
        if case .done(let stdout) = outcome { return stdout }
        return nil
    }

    /// `check --fix` or `bootstrap`: what a remedy says to run, supervised
    /// -- its job kept for Stop -- and Health read again. Every end gives
    /// both buttons back (GUI 6c): done is said finished, a stop stopped,
    /// and a failure failed, in the CLI's words, which stay as the red line
    /// until the next read. `bootstrap` runs `train setup`, so while another
    /// place installs it starts nothing and says what runs.
    public func fix(_ arguments: [String]) {
        guard let binary = binaryURL, fixing == nil else { return }
        let command = arguments.joined(separator: " ")
        if arguments.first == "bootstrap", let running = installElsewhere() {
            tell("\(running) is already running: run \(command) again once it has finished")
            return
        }
        fixing = JobProgress()
        let job = starter.startJob(binary: binary, arguments: arguments, streaming: false)
        fixJob = job
        Task {
            for await update in job.updates { fixing?.apply(update) }
            let status = fixing?.status
            fixJob = nil
            await refresh()
            fixing = nil
            switch status {
            case .done?:
                tell("\(command) finished")
            case .failed(let message)?:
                failure = message
                tell("\(command) failed: \(message)")
            case .stopped?:
                tell("\(command) stopped")
            case .running?, nil:
                tell("\(command) ended without saying how")
            }
        }
    }

    /// Whether the running fix can be stopped: it has not ended yet.
    public var canStopFix: Bool { fixJob != nil }

    /// Stops the running fix as Ctrl-C does, given the media install cards'
    /// grace before it is terminated (GUI 6c); its end gives the buttons
    /// back.
    public func stopFix() async {
        await fixJob?.stop(grace: .seconds(10))
    }

    public func dismissFailure() {
        failure = nil
    }

    // MARK: - The Settings window's own toast (GUI M19)

    /// Whether the Settings window is the active one -- in front, taking the
    /// keyboard -- as its view last said; `false` until it says, and once it
    /// closes, as at launch.
    public private(set) var windowIsActive = false

    /// The one line at the bottom of the Settings window, if one is showing:
    /// the shell's `Toast`, kept as the shell keeps its own.
    public private(set) var toast: Toast?

    private var nextToast = 0

    /// The window says whether it is the active one, on every change, the
    /// first included. A toast showing when it stops being active stays for
    /// its own time: the window still draws it.
    public func windowActive(_ active: Bool) {
        windowIsActive = active
    }

    /// The window closed: not active, and a toast showing is dropped with it.
    public func windowClosed() {
        windowIsActive = false
        toast = nil
    }

    /// The window's toast `id` has had its time; a newer one stays.
    public func dismissToast(_ id: Int) {
        if toast?.id == id {
            toast = nil
        }
    }

    /// The one route for every line Settings says -- its own and the Xcode
    /// pane's: the window's toast while the window is active, where the
    /// person pressed what said it; otherwise the main window's, through
    /// `say`, so a line said with Settings closed or behind is still seen.
    /// Never the only place something is said: the pane that did it shows
    /// it too.
    func tell(_ text: String) {
        guard windowIsActive else {
            say?(text)
            return
        }
        nextToast += 1
        toast = Toast(id: nextToast, text: text)
    }
}

/// The Appearance setting: a theme of the design's three, or the system's,
/// and the text size -- kept in the app's preferences, applied by `styles`.
@MainActor
@Observable
public final class ThemeSettings {
    public enum Choice: String, CaseIterable, Identifiable, Sendable {
        case system
        case light
        case dark
        case contrast

        public var id: String { rawValue }

        public var title: String {
            switch self {
            case .system: "Follow the system"
            case .light: "Graphite Light"
            case .dark: "Graphite Dark"
            case .contrast: "High contrast"
            }
        }
    }

    public enum Size: String, CaseIterable, Identifiable, Sendable {
        case small
        case medium
        case large
        case extraLarge

        public var id: String { rawValue }

        public var title: String {
            switch self {
            case .small: "Small"
            case .medium: "Medium"
            case .large: "Large"
            case .extraLarge: "Extra large"
            }
        }

        /// tokens.json -> type.textSizes.
        public var factor: Double {
            switch self {
            case .small: 12.0 / 13.0
            case .medium: 1
            case .large: 14.0 / 13.0
            case .extraLarge: 15.0 / 13.0
            }
        }
    }

    public var choice: Choice {
        didSet { preferences.theme = choice.rawValue }
    }

    public var size: Size {
        didSet { preferences.textSize = size.rawValue }
    }

    private let preferences: Preferences

    public init(preferences: Preferences) {
        self.preferences = preferences
        choice = preferences.theme.flatMap(Choice.init(rawValue:)) ?? .system
        size = preferences.textSize.flatMap(Size.init(rawValue:)) ?? .medium
    }
}
