import Foundation

/// The Apogee Server window's own route (GUI 10b, drawn by 10a): its places,
/// in the sidebar's order, apart from the harness window's `Destination`.
/// Only the places built are cases -- Server since 10b, Devices and Apps
/// since 10d, Activity and Audit since 10e, People since 10c -- each at its
/// fixed key, so no key ever moves and no place is drawn empty.
public enum ServerPlace: String, CaseIterable, Sendable, Identifiable {
    case server
    case devices
    case apps
    case activity
    case audit
    case people

    public var id: String { rawValue }

    /// The place's name, as the sidebar and the menu say it.
    public var title: String {
        switch self {
        case .server: "Server"
        case .devices: "Devices"
        case .apps: "Apps"
        case .activity: "Activity"
        case .audit: "Audit"
        case .people: "People"
        }
    }

    /// Its key's digit, 10a's: ⌘1 Server, ⌘2 Devices, ⌘3 Apps, ⌘4 Activity,
    /// ⌘5 Audit, ⌘6 People.
    public var digit: String {
        switch self {
        case .server: "1"
        case .devices: "2"
        case .apps: "3"
        case .activity: "4"
        case .audit: "5"
        case .people: "6"
        }
    }

    /// What it is for, under its title.
    public var lead: String {
        switch self {
        case .server: "This Mac’s Apogee server: whether it runs, how it starts, and how clients connect."
        case .devices: "The devices paired with this server. A device pairs at this Mac, with a code that shows only here."
        case .apps: "The apps paired with this server, each held to the scope you approved, never past its person’s access."
        case .activity: "Who is connected now, what each is running, and how much each has used."
        case .audit: "Who changed, approved or used what, and when."
        case .people: "Who uses this server, and what each may use. The owner sees each member’s metadata, never their contents."
        }
    }

    /// The place a remembered name opens: a place not built yet opens Server.
    public static func remembered(_ name: String?) -> ServerPlace {
        name.flatMap(ServerPlace.init(rawValue:)) ?? .server
    }
}

/// One of the window's keys: a place on ⌘ and its digit.
public struct ServerKeyBinding: Hashable, Sendable, Identifiable {
    public let place: ServerPlace
    /// The key: one digit.
    public let key: String
    public let label: String

    public var id: String { place.rawValue }

    /// The chord as the Mac's menus write it: `⌘1`.
    public var symbols: String { "⌘" + key }
}

/// The menu item that opens the window, from the harness's Apogee menu.
public struct ServerWayIn: Hashable, Sendable, Identifiable {
    public let label: String
    /// The key, with ⌥⌘.
    public let key: String

    public var id: String { label }
    public var symbols: String { "⌥⌘" + key.uppercased() }
}

/// The window's keys (10a): its own, taken only while it is the key window,
/// so they never collide with the harness window's ⌘1–⌘0; and its way in,
/// ⌥⌘S, in the Apogee menu from either window, on the Mac that serves alone.
public enum ServerKeyMap {
    /// The window's scene: what the way in opens.
    public static let windowID = "server"

    /// Every place's key, in the sidebar's order.
    public static let places: [ServerKeyBinding] = ServerPlace.allCases.map {
        ServerKeyBinding(place: $0, key: $0.digit, label: $0.title)
    }

    /// The keys that are live: every place's while the server window is the
    /// key window, none while another is.
    public static func live(whenKey isKey: Bool) -> [ServerKeyBinding] {
        isKey ? places : []
    }

    /// The Apogee menu's item: "Apogee Server…" on ⌥⌘S while the local CLI
    /// says this Mac serves, and nothing at all otherwise -- no item, no key.
    public static func wayIn(offered: Bool) -> [ServerWayIn] {
        offered ? [ServerWayIn(label: "Apogee Server…", key: "s")] : []
    }
}
