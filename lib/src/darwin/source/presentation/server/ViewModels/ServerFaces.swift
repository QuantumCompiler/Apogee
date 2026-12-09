import BusinessServer
import Foundation

/// A labelled fact the Server place draws: its name, its value, a note
/// under it, and its tone.
public struct ServerFact: Equatable, Sendable, Identifiable {
    public enum Tone: Sendable, Equatable { case plain, accent, warning, error }

    public let label: String
    public let value: String
    public let note: String?
    public let tone: Tone

    public init(_ label: String, _ value: String, note: String? = nil, tone: Tone = .plain) {
        self.label = label
        self.value = value
        self.note = note
        self.tone = tone
    }

    public var id: String { label + "\u{1F}" + value }
}

/// One row of How clients connect: a `serve` key, its value and where it
/// comes from, and whether the running server still waits for it.
public struct ConnectRow: Equatable, Sendable, Identifiable {
    public let key: ServeKey
    public let label: String
    public let value: String
    public let note: String
    public let owed: Bool

    public var id: String { key.rawValue }
}

/// A button the Server place offers, by what it does.
public enum ServerAct: String, Sendable, Equatable, Identifiable {
    case reload, install, start, restart, stop, uninstall

    public var id: String { rawValue }

    public var label: String {
        switch self {
        case .reload: "Reload"
        case .install: "Install as a background service"
        case .start: "Start"
        case .restart: "Restart…"
        case .stop: "Stop…"
        case .uninstall: "Remove…"
        }
    }
}

/// The question a confirm asks, as 10a draws it.
public struct ConfirmWords: Equatable, Sendable {
    public let title: String
    public let body: String
    public let confirm: String
    public let destructive: Bool
}

/// The Server place's lines, worked out from the reads (10a's words).
extension ServerWindowViewModel {
    /// Server's fallback against an older `apogee` (10a, `server:older`): one
    /// line naming the release that brings it, never an empty place.
    public static let olderLine =
        "This apogee doesn’t report its server yet: serve status, the background service and the config’s serve section arrive with apogee 0.2.4. Until then, run apogee serve at a prompt, and every change applies when the server restarts."
    /// The background service's, against a binary without 62d's verbs.
    public static let olderServiceLine =
        "This apogee can’t run the server as a background service yet: serve service arrives with apogee 0.2.4. Until then, run apogee serve at a prompt."
    /// How clients connect's, against a binary without 62c's section.
    public static let olderSettingsLine =
        "This apogee doesn’t keep how clients connect in its config yet: the serve section arrives with apogee 0.2.4. Until then, give serve its flags at a prompt."
    /// What the window says once this Mac no longer serves while it is open.
    public static let goneLine =
        "This Mac no longer serves: no server of this install runs, no background service is installed, and the config holds no serve section. Set one up at a prompt with apogee serve."
    /// Under the service, once installed.
    public static let keptLine = "Quitting Apogee leaves the server running: launchd keeps it, not the app."

    /// The place's one line instead of its parts: Server's fallback, or its
    /// read's failure in the CLI's words; `nil` when the status was read.
    public var fallback: String? {
        switch status {
        case .older: Self.olderLine
        case .failed(let words): words
        default: nil
        }
    }

    /// The server's address in the window's header: where it listens, or
    /// that it runs on this Mac.
    public var whereLine: String {
        if let server = status?.value?.server, server.isRunning { return "on this Mac · \(server.url)" }
        return "on this Mac"
    }

    /// The window's subtitle: the binary's version line, so a development
    /// build says so.
    public var subtitle: String { binary?.versionLine ?? "" }

    /// Running: where, who may connect, what it serves, what it does now.
    /// Stopped: that it is not running, and a record's last words.
    public var statusFacts: [ServerFact] {
        guard let status = status?.value else { return [] }
        guard let server = status.server, server.isRunning else {
            let last = status.server
            return [
                ServerFact(
                    "Status", "Not running",
                    note: last?.problem.map { "its last record: \($0)" } ?? "no server of this install answers", tone: .warning)
            ] + (last.map { [ServerFact("Last address", $0.url, note: "started \($0.started) · apogee \($0.version)")] } ?? [])
        }
        var facts = [
            ServerFact(
                "Status", "Running",
                note: "since \(server.started) · apogee \(server.version)"
                    + (server.managedBy.map { " · launchd’s \($0)" } ?? " · started at a prompt"),
                tone: .accent),
            ServerFact("Address", server.url, note: server.tls ? "TLS, pinned by each paired device" : "no TLS"),
            ServerFact(
                "Who may connect", server.devicesOnly ? "Paired devices and apps only" : "Anyone who can reach it",
                note: server.allowRemote ? "from other machines" : "this Mac only"),
            ServerFact(
                "Models served", server.backends.map { $0.name + ($0.isDefault ? " (default)" : "") }.joined(separator: ", "),
                note: server.backends.filter { !$0.state.isEmpty }.map { "\($0.name): \($0.state.replacingOccurrences(of: "_", with: " "))" }
                    .joined(separator: " · ")),
            ServerFact("Tools", server.tools ? "On" : "Off"),
        ]
        if let live = server.live {
            facts.append(
                ServerFact(
                    "Now", "\(Self.count(live.sessions, "session")) · \(Self.count(live.open, "connection")) · \(live.inFlight) answering",
                    note: "this window’s own read is one of them"))
        }
        return facts
    }

    /// The changes the file holds that the running server waits for (62b).
    public var pendingFacts: [ServerFact] {
        (status?.value?.server?.drift ?? []).map { drift in
            let note: String =
                switch drift.status {
                case "restart": "needs a restart" + (drift.why.map { ": \($0)" } ?? "")
                case "held_by_flag": "held by a flag it was started with"
                default: "applied at the next reload"
                }
            return ServerFact(drift.field, "\(drift.onDisk) in the file · \(drift.served) served", note: note, tone: .warning)
        }
    }

    /// The Status section's buttons: Reload while it runs, where the binary has it.
    public var statusActs: [ServerAct] {
        status?.value?.server?.isRunning == true && hasReload ? [.reload] : []
    }

    /// The background service, its buttons, and the line under them; against
    /// a binary without 62d's verbs, the line that says to run serve at a prompt.
    public var serviceFacts: [ServerFact] {
        guard let service = service?.value else { return [] }
        guard service.installed else {
            return [ServerFact("Background service", "Not installed", note: "the server runs only while a prompt keeps it")]
        }
        return [
            ServerFact(
                "Background service", service.running ? "Installed, running" : "Installed, stopped",
                note: "launchd’s \(service.label)" + (service.pid.map { ", pid \($0)" } ?? ""),
                tone: service.running ? .accent : .warning),
            ServerFact("Starts", service.starts),
        ] + service.problems.map { ServerFact("Problem", $0, tone: .error) }
    }

    public var serviceActs: [ServerAct] {
        guard let service = service?.value, service.supported else { return [] }
        guard service.installed else { return [.install] }
        return service.running ? [.restart, .stop, .uninstall] : [.start, .uninstall]
    }

    public var serviceLine: String {
        switch service {
        case .older: Self.olderServiceLine
        case .failed(let words): words
        case .read(let service) where !service.supported: "This Mac has no launchd for the server: run apogee serve at a prompt."
        case .read(let service) where !service.installed: "Or run apogee serve at a prompt."
        case .read: Self.keptLine
        case nil: ""
        }
    }

    /// How clients connect: 62c's keys, each said with where it comes from,
    /// and owed a restart while the running server serves another value.
    public var connectRows: [ConnectRow] {
        guard let settings = settings?.value else { return [] }
        let server = status?.value?.server
        func row(_ key: ServeKey, _ label: String, _ shown: (String) -> String = { $0 }) -> ConnectRow {
            let owed = server?.drift(of: key.path) != nil
            let from = settings.isSet(key) ? "set in the config" : "the default"
            return ConnectRow(
                key: key, label: label, value: shown(settings.value(key)), note: owed ? "\(from) · needs a restart" : from, owed: owed)
        }
        return [
            row(.bind, "Listen on") { $0 == "0.0.0.0" ? "Every network (0.0.0.0)" : $0 },
            row(.port, "Port"),
            row(.allowRemote, "Other machines") { $0 == "true" ? "Allowed" : "Not allowed" },
            row(.tls, "TLS"),
            row(.devicesOnly, "Paired devices only") { $0 == "true" ? "Yes" : "No" },
            row(.openaiDoor, "OpenAI-compatible door") { $0 == "true" ? "On" : "Off" },
            row(.tools, "Tools for callers") { $0 == "true" ? "On" : "Off" },
            row(.sessionTTL, "Idle sessions end after") { "\($0) min" },
        ]
    }

    /// The line under How clients connect: what a change does, or the
    /// fallback against a binary without the section.
    public var connectLine: String {
        switch settings {
        case .older: Self.olderSettingsLine
        case .failed(let words): words
        default: "Each change is apogee config set serve.‹key›, read back here, and says whether it applied now or needs a restart."
        }
    }

    /// `key`'s value as `config set` takes it, for the form's control.
    public func setting(_ key: ServeKey) -> String {
        settings?.value?.value(key) ?? ""
    }

    /// A button pressed: run, or asked first.
    public func act(_ act: ServerAct) async {
        switch act {
        case .reload: await reload()
        case .install: await install()
        case .start: await start()
        case .restart, .stop, .uninstall:
            ask(act == .restart ? .restart : act == .stop ? .stop : .uninstall)
            // Who it drops, read now (GUI 10e): the question names them once it lands.
            await activity.read()
        }
    }

    /// The question each confirm asks, naming what it drops: who is
    /// connected now, as Activity last read it (10e) -- anything connected,
    /// until it has -- or the device and the apps that go with it (10d), or
    /// what the mark allows.
    public func words(_ kind: ServerConfirm) -> ConfirmWords {
        let dropping = Self.dropping(activity.connectedNow)
        return switch kind {
        case .stop:
            ConfirmWords(
                title: "Stop the server?", body: "\(dropping) It stays stopped until you start it, or until you next log in.",
                confirm: "Stop", destructive: true)
        case .restart:
            ConfirmWords(
                title: "Restart the server?", body: "\(dropping) Each reconnects on its own; a change waiting for a restart applies.",
                confirm: "Restart", destructive: false)
        case .uninstall:
            ConfirmWords(
                title: "Remove the background service?",
                body: "\(dropping) The server no longer starts at login. Your config, devices and people stay.", confirm: "Remove",
                destructive: true)
        case .revokeDevice(let name):
            ConfirmWords(
                title: "Revoke \(name)?",
                body: "It can’t reach this server again until it pairs again."
                    + (devices.apps(on: name).isEmpty ? "" : " Its apps go with it: \(devices.apps(on: name).joined(separator: ", ")).")
                    , confirm: "Revoke", destructive: true)
        case .revokeApp(let name):
            ConfirmWords(
                title: "Revoke \(name)?", body: "It can’t reach this server again until it pairs again at this Mac.", confirm: "Revoke",
                destructive: true)
        case .markAdmin(let name):
            ConfirmWords(
                title: "Let \(name) administer this server?",
                body:
                    "From that device someone could change the config, pair and revoke devices, and manage people, as you can at this Mac. Off by default; turn it off again here.",
                confirm: "Allow", destructive: false)
        case .removePerson(let name): people.removeWords(name)
        case .revokeGrant(let name):
            ConfirmWords(
                title: "Take the household key from \(name)?",
                body: "It applies now: \(name) uses this server’s local models only, and a call on a cloud backend is refused.",
                confirm: "Take it away", destructive: true)
        case .forgetGrants(let name):
            ConfirmWords(
                title: "Forget \(name)’s standing answers?",
                body: "Each tool and website they answered always for is asked again.", confirm: "Forget", destructive: true)
        }
    }

    /// What Stop, Restart and Remove drop: each connected now by name, from
    /// Activity's last read; anything connected, before one lands.
    static func dropping(_ connected: [String]?) -> String {
        guard let connected else { return "Anything connected now is dropped." }
        if connected.isEmpty { return "Nothing is connected now." }
        return "\(connected.count) connected now \(connected.count == 1 ? "is" : "are") dropped: \(connected.joined(separator: ", "))."
    }

    static func count(_ number: Int, _ one: String) -> String {
        "\(number) \(one)\(number == 1 ? "" : "s")"
    }
}
