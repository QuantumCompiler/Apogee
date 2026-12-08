import BusinessServer
import Foundation
import Observation

/// Words for a time the CLI printed (UTC), as the window says it: `11:58`
/// today, else `Dec 8` -- in the person's own time zone.
enum ServerTime {
    static func words(_ printed: String, now: Date, zone: TimeZone = .current) -> String {
        guard let time = date(printed) else { return printed }
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = zone
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.timeZone = zone
        formatter.dateFormat = calendar.isDate(time, inSameDayAs: now) ? "HH:mm" : "MMM d"
        return formatter.string(from: time)
    }

    /// A time the CLI printed, with or without milliseconds (an audit
    /// entry's has them, GUI 10e).
    static func date(_ printed: String) -> Date? {
        if let time = PairingTicket.time(printed) { return time }
        let fractional = ISO8601DateFormatter()
        fractional.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return fractional.date(from: printed)
    }

    static func count(_ number: Int, _ one: String, _ many: String) -> String {
        "\(number) \(number == 1 ? one : many)"
    }
}

/// A paired device as Devices draws its row.
public struct DeviceRow: Sendable, Equatable, Identifiable {
    public let name: String
    /// Whose, when paired, when last seen, and its apps.
    public let detail: String
    /// The mark (62g); `nil` when the binary says nothing of it.
    public let admin: Bool?
    public let apps: [String]

    public var id: String { name }
}

/// A pairing still waiting, as Devices and Apps draw it: never its code.
public struct WaitingRow: Sendable, Equatable, Identifiable {
    public let id: String
    public let words: String
}

/// Devices (GUI 10d, drawn by 10a): the devices paired with this Mac's
/// server and the pairings waiting, from `devices list`; Pair…, Rename…,
/// Revoke… (asked first, naming the apps that go with it), a waiting code
/// withdrawn, and 62g's mark -- "May administer from this device", asked
/// before it is turned on. Every change is the verb a person types, run in
/// the window's one queue and read back. Against a binary without a verb,
/// its control is not drawn, or says its fallback line.
///
/// It holds no code, token or hash: `devices list` carries none (SwiftUI-free, ADR 0002).
@MainActor
@Observable
public final class DevicesViewModel {
    /// The last read, `nil` until made.
    public private(set) var list: ServerRead<PairedDevices>?
    weak var window: ServerWindowViewModel?

    init() {}

    /// Devices' fallback against an older `apogee` (10a, `server:older`).
    public static let olderLine = "This apogee doesn’t pair devices yet: devices arrives with apogee 0.2.3."
    /// The mark's, against a binary without 62g's `devices admin`.
    public static let olderMarkLine =
        "This apogee can’t let a device administer this server yet: devices admin arrives with apogee 0.2.4. Until then, administering is this Mac’s alone."
    /// Nothing paired yet.
    public static let emptyLine = "No device is paired. Pair one at this Mac: the code shows here, and nowhere else."

    /// `devices list`, read.
    func read() async {
        guard let reader = window?.reader else { return }
        list = await reader.devices()
    }

    /// The place's one line instead of its parts: the fallback, or the read's
    /// failure in the CLI's words.
    public var fallback: String? {
        switch list {
        case .older: Self.olderLine
        case .failed(let words): words
        default: nil
        }
    }

    public var rows: [DeviceRow] {
        guard let list = list?.value, let window else { return [] }
        let now = window.now()
        return list.devices.map { device in
            let apps = list.apps(on: device.name)
            let detail =
                "\(device.person) · paired \(ServerTime.words(device.pairedAt, now: now)) · last seen \(ServerTime.words(device.lastSeen, now: now))"
                + (apps.isEmpty ? "" : " · apps: \(apps.joined(separator: ", "))")
            return DeviceRow(name: device.name, detail: detail, admin: device.admin, apps: apps)
        }
    }

    /// The device pairings still waiting, each with its expiry and tries left.
    public var waiting: [WaitingRow] {
        guard let list = list?.value, let window else { return [] }
        return list.pending.filter { $0.isWaiting && $0.kind == "device" }.map { Self.waitingRow($0, now: window.now()) }
    }

    static func waitingRow(_ row: PendingPairing, now: Date) -> WaitingRow {
        WaitingRow(
            id: row.id,
            words: "Waiting to pair \(row.name.isEmpty ? "a device" : row.name) · expires \(ServerTime.words(row.expires, now: now)) · "
                + ServerTime.count(row.attemptsLeft, "try", "tries") + " left")
    }

    /// The line under an empty list.
    public var empty: String {
        guard let list = list?.value, list.devices.isEmpty else { return "" }
        return Self.emptyLine
    }

    /// The apps on `device`, as the last read listed them: what revoking it takes.
    public func apps(on device: String) -> [String] {
        list?.value?.apps(on: device) ?? []
    }

    /// Whether the binary has 62g's mark: its control drawn, else its fallback line.
    public var canMark: Bool { window?.offers("devices", "admin") ?? false }
    /// Whether the binary has 62h's rename.
    public var canRename: Bool { window?.offers("devices", "rename") ?? false }
    /// Whether the binary has 62h's pending verbs: a waiting code can be withdrawn.
    public var canCancel: Bool { window?.offers("devices", "pending") ?? false }

    // MARK: - Acts

    /// Pair…: the pairing sheet.
    public func pair() async {
        await window?.openPairing()
    }

    public func revoke(_ name: String) {
        window?.ask(.revokeDevice(name))
    }

    public func rename(_ name: String) {
        window?.askRename(RenameSubject(.device, name))
    }

    /// The mark turned on (asked first: it lets the device administer) or off (at once).
    public func setMark(_ name: String, on: Bool) async {
        if on {
            window?.ask(.markAdmin(name))
        } else {
            await window?.change(ServerVerbs.mark(name, on: false), readBack: window?.devicesAndApps)
        }
    }

    /// A waiting code withdrawn: the exchange refuses it as one never minted.
    public func cancel(_ id: String) async {
        await window?.change(ServerVerbs.cancel(id), readBack: window?.devicesAndApps)
    }
}

/// A paired app as Apps draws its row.
public struct AppRow: Sendable, Equatable, Identifiable {
    public let name: String
    /// Its device, whose, when last seen.
    public let detail: String
    /// What it may use, in plain words.
    public let may: String
    /// What it asks for beyond that, or empty.
    public let asks: String
    /// What its scope holds beyond its person's access (63a), or empty: drawn struck through.
    public let beyond: String

    public var id: String { name }
}

/// An `AppScope` part's words, as `apps pair` prints them (10a).
extension AppScope.Part {
    public var words: String {
        switch self {
        case .backends: "Models"
        case .collections: "Collections"
        case .tools: "Tool classes"
        case .commands: "Commands"
        case .tasks: "Task kinds"
        }
    }
}

extension AppScope {
    /// The scope in plain words: each part that holds anything, or `nothing`.
    public var words: String {
        let parts = Part.allCases.filter { !self[$0].isEmpty }.map { "\($0.words.lowercased()): \(self[$0].joined(separator: ", "))" }
        return parts.isEmpty ? "nothing" : parts.joined(separator: " · ")
    }
}

/// Apps (GUI 10d, drawn by 10a): each app paired with this Mac's server, its
/// device and person, its scope in plain words and what it asks for beyond
/// it, from `apps list`; Scope… (the editor, with Grant), Rename…, Revoke…
/// (asked first), and an app's waiting code withdrawn. Every change is the
/// verb a person types, read back (SwiftUI-free, ADR 0002).
@MainActor
@Observable
public final class AppsViewModel {
    public private(set) var list: ServerRead<PairedApps>?
    weak var window: ServerWindowViewModel?

    init() {}

    public static let olderLine = "This apogee doesn’t pair apps yet: apps arrives with apogee 0.2.3."
    public static let emptyLine =
        "No app is paired. An app pairs at this Mac with apogee apps pair, which says what it may and may not do before its code."

    func read() async {
        guard let reader = window?.reader else { return }
        list = await reader.apps()
    }

    public var fallback: String? {
        switch list {
        case .older: Self.olderLine
        case .failed(let words): words
        default: nil
        }
    }

    public var rows: [AppRow] {
        guard let list = list?.value, let window else { return [] }
        let now = window.now()
        return list.apps.map { app in
            AppRow(
                name: app.name, detail: "on \(app.device) · \(app.person) · last seen \(ServerTime.words(app.lastSeen, now: now))",
                may: "May use \(app.scope.words)", asks: app.asksMore ? "Asks for: \(app.asksFor.words)" : "",
                beyond: app.beyond.isEmpty ? "" : "Beyond \(app.person)’s access: \(app.beyond.words)")
        }
    }

    /// The app pairings still waiting.
    public var waiting: [WaitingRow] {
        guard let list = list?.value, let window else { return [] }
        return list.pending.filter { $0.isWaiting && $0.kind == "app" }.map { row in
            WaitingRow(
                id: row.id,
                words: "Waiting to pair \(row.name)\(row.on.map { " on \($0)" } ?? "") · expires \(ServerTime.words(row.expires, now: window.now())) · "
                    + ServerTime.count(row.attemptsLeft, "try", "tries") + " left")
        }
    }

    public var empty: String {
        guard let list = list?.value, list.apps.isEmpty, list.pending.allSatisfy({ !$0.isWaiting }) else { return "" }
        return Self.emptyLine
    }

    /// The app `name`, as last read.
    public func app(_ name: String) -> PairedApp? {
        list?.value?.apps.first { $0.name == name }
    }

    public var canRename: Bool { window?.offers("apps", "rename") ?? false }
    public var canCancel: Bool { window?.offers("devices", "pending") ?? false }

    public func scope(_ name: String) {
        window?.openScope(name)
    }

    public func revoke(_ name: String) {
        window?.ask(.revokeApp(name))
    }

    public func rename(_ name: String) {
        window?.askRename(RenameSubject(.app, name))
    }

    public func cancel(_ id: String) async {
        await window?.change(ServerVerbs.cancel(id), readBack: window?.devicesAndApps)
    }
}
