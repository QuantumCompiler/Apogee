import BusinessServer
import Foundation
import Observation

/// One credential as Activity draws it (10a's `server:activity`): its name
/// and kind, whether it is connected, what it is running, its requests by
/// outcome and its use per backend. Never a message, an answer or a title:
/// `serve activity` carries none.
public struct ActivityFace: Sendable, Equatable, Identifiable {
    public let id: String
    public let name: String
    /// Device, App, This Mac (the admin token) or Unpaired.
    public let kind: String
    /// `connected`, `revoked`, or when it was last seen.
    public let state: String
    public let connected: Bool
    /// Its live sessions and its requests in flight, each a line.
    public let running: [String]
    public let requests: String
    /// Each backend's requests and tokens, an estimate said as one.
    public let use: [String]
}

/// Activity (GUI 10e, drawn by 10a): who is connected to this Mac's running
/// server, what each credential is running and how much it has used, from
/// `serve activity` -- read every two seconds while it is the place shown
/// and the window can be seen, as the window polls the place in view. Metadata
/// only, with the honesty line beside it; read-only. Against a binary without
/// the verb, 10a's fallback line naming the release that brings it, nothing
/// run (SwiftUI-free, ADR 0002).
@MainActor
@Observable
public final class ActivityViewModel {
    /// The last read, `nil` until made.
    public private(set) var list: ServerRead<ServeActivity>?
    weak var window: ServerWindowViewModel?

    init() {}

    /// Activity's fallback against an older `apogee` (10a, `server:older`).
    public static let olderLine = "This apogee doesn’t report who is connected yet: serve activity arrives with apogee 0.2.4."
    /// The honesty line (the user's call, 2026-11-14; 10a's words).
    public static let honestyLine = "Apogee doesn’t show anyone’s conversations here. Anyone who controls this Mac can still read its disk."
    /// Nobody has used the server since it started.
    public static let emptyLine = "Nobody has used this server since it started."

    public var honesty: String { Self.honestyLine }

    /// `serve activity`, read -- or, where the binary's completion says it
    /// has no such verb, its fallback with nothing run.
    func read() async {
        guard let window, let reader = window.reader else { return }
        guard window.hasActivity else {
            list = .older
            return
        }
        list = await reader.activity()
        // Which backends bill the household key (GUI 10c): 63c's usage, read once.
        if window.people.usage == nil { await window.people.readUsage() }
    }

    /// The place's one line instead of its parts: the fallback, or the
    /// read's failure in the CLI's words -- no server running among them.
    public var fallback: String? {
        switch list {
        case .older: Self.olderLine
        case .failed(let words): words
        default: nil
        }
    }

    /// The heading: since when the server has counted.
    public var since: String {
        guard let activity = list?.value, let window, !activity.since.isEmpty else { return "" }
        return "Since the server started, \(ServerTime.words(activity.since, now: window.now()))"
    }

    /// Every credential's row, connected first, each in the CLI's order.
    public var rows: [ActivityFace] {
        guard let activity = list?.value, let window else { return [] }
        let now = window.now()
        let ordered = activity.rows.filter(\.connected) + activity.rows.filter { !$0.connected }
        let billed = window.people.usage?.value?.meteredBackends ?? []
        return ordered.map { Self.face($0, now: now, billed: billed) }
    }

    public var empty: String {
        guard let activity = list?.value, activity.rows.isEmpty else { return "" }
        return Self.emptyLine
    }

    /// Who is connected now, by name, as the last read said: the admin
    /// token's row left out, since this window's own reads keep it connected.
    /// `nil` until a read lands.
    public var connectedNow: [String]? {
        guard let activity = list?.value else { return nil }
        return activity.rows.filter { $0.connected && $0.kind != "admin" }.map(\.label)
    }

    /// `billed`: the backends 63c's usage counts as metered -- each one's use
    /// marked billed, on the household key (GUI 10c).
    static func face(_ row: ActivityRow, now: Date, billed: Set<String> = []) -> ActivityFace {
        let kind: String =
            switch row.kind {
            case "device": "Device"
            case "app": "App"
            case "admin": "This Mac"
            case "anonymous": "Unpaired"
            default: row.kind
            }
        let state =
            row.revoked ? "revoked" : row.connected ? "connected" : "last seen \(row.lastSeen.map { ServerTime.words($0, now: now) } ?? "never")"
        let sessions = row.sessions.map { "a session on \($0.backend), \(ServerTime.count($0.turns, "turn", "turns")), \($0.state)" }
        let calls = row.inFlight.filter { $0.state != "attached" }.map { call in
            let on = call.backend ?? "this server"
            return call.state == "queued"
                ? "a request queued on \(on)\(call.place.map { ", place \($0)" } ?? "")" : "a request \(call.state) on \(on)"
        }
        let requests =
            "\(row.requests.ok) answered · \(row.requests.refused) refused · \(row.requests.failed) failed · \(row.requests.cancelled) cancelled"
        let use = row.backends.map { backend in
            let requests = ServerTime.count(backend.requests, "request", "requests")
            let mark = billed.contains(backend.name) ? " · billed" : ""
            if backend.reported == 0 && backend.estimated > 0 {
                return "\(backend.name): \(requests), about \(tokens(backend.estimated)), estimated\(mark)"
            }
            return "\(backend.name): \(requests), \(tokens(backend.reported))\(mark)"
        }
        return ActivityFace(
            id: row.key, name: row.label, kind: kind, state: state, connected: row.connected, running: sessions + calls,
            requests: requests, use: use)
    }

    static func tokens(_ count: Int) -> String {
        "\(count.formatted(.number.locale(Locale(identifier: "en_US")))) token\(count == 1 ? "" : "s")"
    }
}
