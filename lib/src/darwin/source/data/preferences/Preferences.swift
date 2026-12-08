import Foundation
import Synchronization

/// Where the app keeps a value between launches, by key: `UserDefaults` in
/// the app, a dictionary in a test.
public protocol KeyValueStore: Sendable {
    func string(forKey key: String) -> String?
    func set(_ value: String?, forKey key: String)
}

/// The GUI's own settings -- never the CLI's config, which only the CLI edits.
public final class Preferences: Sendable {
    private let store: any KeyValueStore

    /// The keys, spelled once.
    enum Key {
        static let binaryOverride = "binaryOverride"
        static let route = "route"
        static let serverRoute = "serverRoute"
        static let sidebarHidden = "sidebarHidden"
        static let sidebarWidth = "sidebarWidth"
        static let inspectorOpen = "inspectorOpen"
        static let inspectorWidth = "inspectorWidth"
        static let openChat = "openChat"
        static let videoFolders = "videoFolders"
        static let voiceFolders = "voiceFolders"
        static let theme = "theme"
        static let textSize = "textSize"
        static let pairedServers = "pairedServers"
        static let activeConnection = "activeConnection"
        static let deviceGrants = "deviceGrants"
    }

    public init(store: any KeyValueStore) {
        self.store = store
    }

    /// The app's own preferences: its standard defaults, whose domain in the
    /// app is its bundle identifier -- `com.quantumcompiler.apogee`, or the dev
    /// channel's `com.quantumcompiler.apogee.dev`, so a development build never
    /// reads or writes the installed app's (GUI M18). (A suite named for the
    /// app's own identifier is refused by `UserDefaults`, and would keep
    /// nothing.)
    public static func standard() -> Preferences {
        Preferences(store: DefaultsStore(.standard))
    }

    /// The `apogee` binary the user pointed the app at, ahead of every place
    /// discovery looks; `nil` when they have not.
    public var binaryOverride: URL? {
        get {
            store.string(forKey: Key.binaryOverride)
                .flatMap { $0.isEmpty ? nil : URL(fileURLWithPath: $0) }
        }
        set {
            store.set(newValue?.path, forKey: Key.binaryOverride)
        }
    }

    /// The place the window last showed, by its name; `nil` before the first.
    public var route: String? {
        get { store.string(forKey: Key.route).flatMap { $0.isEmpty ? nil : $0 } }
        set { store.set(newValue, forKey: Key.route) }
    }

    /// The place the Apogee Server window last showed, by its name -- its
    /// own, apart from the harness window's (GUI 10b); `nil` before the first.
    public var serverRoute: String? {
        get { store.string(forKey: Key.serverRoute).flatMap { $0.isEmpty ? nil : $0 } }
        set { store.set(newValue, forKey: Key.serverRoute) }
    }

    /// Whether the person hid the sidebar.
    public var sidebarHidden: Bool {
        get { bool(Key.sidebarHidden) }
        set { setBool(newValue, Key.sidebarHidden) }
    }

    /// The sidebar's width in points, as the person last dragged it.
    public var sidebarWidth: Double {
        get { store.string(forKey: Key.sidebarWidth).flatMap(Double.init) ?? 256 }
        set { store.set(String(newValue), forKey: Key.sidebarWidth) }
    }

    /// Whether the inspector is open beside a session.
    public var inspectorOpen: Bool {
        get { bool(Key.inspectorOpen) }
        set { setBool(newValue, Key.inspectorOpen) }
    }

    /// The inspector's width in points, as the person last dragged it.
    public var inspectorWidth: Double {
        get { store.string(forKey: Key.inspectorWidth).flatMap(Double.init) ?? 360 }
        set { store.set(String(newValue), forKey: Key.inspectorWidth) }
    }

    /// The saved conversation open in Sessions, by its id; `nil` for a new
    /// one not yet saved.
    public var openChat: String? {
        get { store.string(forKey: Key.openChat).flatMap { $0.isEmpty ? nil : $0 } }
        set { store.set(newValue, forKey: Key.openChat) }
    }

    /// The folders the person added to the video library, beyond ~/Movies/Apogee.
    public var videoFolders: [String] {
        get { list(Key.videoFolders) }
        set { setList(newValue, Key.videoFolders) }
    }

    /// The folders the person added to the voice library, beyond ~/Music/Apogee.
    public var voiceFolders: [String] {
        get { list(Key.voiceFolders) }
        set { setList(newValue, Key.voiceFolders) }
    }

    /// The Appearance setting's theme, by name; `nil` follows the system.
    public var theme: String? {
        get { store.string(forKey: Key.theme).flatMap { $0.isEmpty ? nil : $0 } }
        set { store.set(newValue, forKey: Key.theme) }
    }

    /// The Appearance setting's text size, by name; `nil` is medium.
    public var textSize: String? {
        get { store.string(forKey: Key.textSize).flatMap { $0.isEmpty ? nil : $0 } }
        set { store.set(newValue, forKey: Key.textSize) }
    }

    /// The servers this Mac paired with, as `DataConnections` writes them
    /// (GUI 7a): names, addresses, ports, channels and dates -- never a token
    /// or a pin, which the Keychain alone holds. `nil` before the first.
    public var pairedServers: String? {
        get { store.string(forKey: Key.pairedServers).flatMap { $0.isEmpty ? nil : $0 } }
        set { store.set(newValue, forKey: Key.pairedServers) }
    }

    /// The connection the app uses, app-wide, as `DataConnections` names it
    /// (GUI 7a); `nil` is This Mac.
    public var activeConnection: String? {
        get { store.string(forKey: Key.activeConnection).flatMap { $0.isEmpty ? nil : $0 } }
        set { store.set(newValue, forKey: Key.activeConnection) }
    }

    /// The folders this Mac lets a paired server's sessions work in (GUI
    /// 7b), one a line -- the server's id, the date it was granted and the
    /// folder's path, split by tabs -- in the order granted. A line it cannot
    /// read is left out.
    public var deviceGrants: [DeviceGrant] {
        get { list(Key.deviceGrants).compactMap(DeviceGrant.init(line:)) }
        set { setList(newValue.map(\.line), Key.deviceGrants) }
    }

    /// Paths, kept one a line.
    func list(_ key: String) -> [String] {
        (store.string(forKey: key) ?? "").split(separator: "\n").map(String.init).filter { !$0.isEmpty }
    }

    func setList(_ value: [String], _ key: String) {
        store.set(value.isEmpty ? nil : value.joined(separator: "\n"), forKey: key)
    }

    /// A flag, kept as `true` or absent.
    func bool(_ key: String) -> Bool {
        store.string(forKey: key) == "true"
    }

    func setBool(_ value: Bool, _ key: String) {
        store.set(value ? "true" : nil, forKey: key)
    }
}

/// `UserDefaults` as a `KeyValueStore`.
public struct DefaultsStore: KeyValueStore, @unchecked Sendable {
    private let defaults: UserDefaults

    public init(_ defaults: UserDefaults) {
        self.defaults = defaults
    }

    public func string(forKey key: String) -> String? { defaults.string(forKey: key) }

    public func set(_ value: String?, forKey key: String) {
        if let value { defaults.set(value, forKey: key) } else { defaults.removeObject(forKey: key) }
    }
}

/// A store in memory: a test's, or a session that keeps nothing.
public final class MemoryStore: KeyValueStore {
    private let values: Mutex<[String: String]>

    public init(_ values: [String: String] = [:]) {
        self.values = Mutex(values)
    }

    public func string(forKey key: String) -> String? { values.withLock { $0[key] } }

    public func set(_ value: String?, forKey key: String) { values.withLock { $0[key] = value } }
}

/// One folder this Mac offers one paired server's sessions (GUI 7b): its
/// files, and the shell and git run in it, through this Mac's own `apogee`.
/// Kept as the folder's path: the app is not sandboxed, so no bookmark is
/// needed to reach it again.
public struct DeviceGrant: Sendable, Equatable, Identifiable {
    /// The paired server's id (`PairedServer.id`).
    public let server: String
    /// The folder's path.
    public let folder: String
    public let granted: Date

    public init(server: String, folder: String, granted: Date) {
        self.server = server
        self.folder = folder
        self.granted = granted
    }

    /// A grant is one per server and folder.
    public var id: String { Self.key(server: server, folder: folder) }

    public static func key(server: String, folder: String) -> String { server + "\t" + folder }

    /// As `Preferences` keeps it: server, date, folder, split by tabs.
    var line: String { [server, Self.dates.string(from: granted), folder].joined(separator: "\t") }

    init?(line: String) {
        let parts = line.split(separator: "\t", maxSplits: 2, omittingEmptySubsequences: false).map(String.init)
        guard parts.count == 3, !parts[0].isEmpty, !parts[2].isEmpty, let date = Self.dates.date(from: parts[1]) else {
            return nil
        }
        self.init(server: parts[0], folder: parts[2], granted: date)
    }

    nonisolated(unsafe) private static let dates = ISO8601DateFormatter()
}
