import BusinessServer
import Foundation
import Observation

/// One audit entry as Audit draws its row (10a's `server:audit`): when, who,
/// what to what, and how it ended. Names and outcomes, never contents.
public struct AuditFace: Sendable, Equatable, Identifiable {
    public let id: Int
    public let time: String
    public let who: String
    public let what: String
    public let outcome: String
    /// Whether it did not end `ok`: drawn in the warning tone.
    public let refused: Bool
}

/// Audit (GUI 10e, drawn by 10a): who changed, approved or used what on this
/// Mac's install and its server, and when, from `audit list` -- newest first
/// as the CLI lists them, filtered by who and by kind through the CLI's own
/// `--actor` and `--door`, so the newest listed are the newest that match.
/// Read-only: nothing here changes or clears the log. A reply for a filter no
/// longer chosen is dropped. Against a binary without the verb, 10a's
/// fallback line naming the release that brings it (SwiftUI-free, ADR 0002).
@MainActor
@Observable
public final class AuditViewModel {
    /// The last read, `nil` until made.
    public private(set) var list: ServerRead<AuditLog>?
    /// What is asked for: by who and by kind.
    public private(set) var filter = AuditFilter()
    weak var window: ServerWindowViewModel?

    init() {}

    /// Audit's fallback against an older `apogee` (10a, `server:older`).
    public static let olderLine = "Nothing is recorded yet: the audit log arrives with apogee 0.2.4."
    /// Nothing recorded matches the filter.
    public static let emptyLine = "Nothing recorded matches."
    /// The filter by who, in 10a's words.
    public static let whoWords: [(AuditWho, String)] = [(.everyone, "Everyone"), (.local, "This Mac"), (.device, "Devices"), (.app, "Apps")]
    /// The filter by kind of act: the doors the CLI records through.
    public static let kindWords: [(AuditKind, String)] = [
        (.everything, "Everything"), (.cli, "At a prompt"), (.admin, "Administering"), (.inference, "Answers"),
        (.harness, "Sessions"), (.command, "Commands"),
    ]

    /// `audit list` under the filter, read; a reply that lands after the
    /// filter moved on is dropped.
    func read() async {
        guard let reader = window?.reader else { return }
        let asked = filter
        let read = await reader.audit(asked)
        guard asked == filter else { return }
        list = read
    }

    /// Shows only `who`'s entries, read again.
    public func choose(who: AuditWho) async {
        guard who != filter.who else { return }
        filter = AuditFilter(who: who, kind: filter.kind)
        await read()
    }

    /// Shows only `kind`'s entries, read again.
    public func choose(kind: AuditKind) async {
        guard kind != filter.kind else { return }
        filter = AuditFilter(who: filter.who, kind: kind)
        await read()
    }

    public var fallback: String? {
        switch list {
        case .older: Self.olderLine
        case .failed(let words): words
        default: nil
        }
    }

    /// What the log keeps, and that it is read-only (10a's words).
    public var keeps: String {
        guard let log = list?.value else { return "" }
        return "Kept \(log.keepDays) days: who, what and when, never what was asked. Read-only; nothing here clears it."
    }

    /// Where the list stops: more matched than it holds, or lines the CLI could not read.
    public var more: String {
        guard let log = list?.value else { return "" }
        var lines: [String] = []
        if log.truncated { lines.append("Only the newest \(log.entries.count) are listed: apogee audit list --limit shows more.") }
        if log.skipped > 0 { lines.append("\(ServerTime.count(log.skipped, "line", "lines")) of the log could not be read, and are left as written.") }
        return lines.joined(separator: " ")
    }

    public var rows: [AuditFace] {
        guard let log = list?.value, let window else { return [] }
        let now = window.now()
        return log.entries.enumerated().map { index, entry in
            let what = entry.action + (entry.target.isEmpty ? "" : " · " + entry.target.joined(separator: ", "))
            let outcome =
                entry.outcome == "ok" ? "done" : entry.outcome + (entry.reason.map { ": \($0)" } ?? "")
            return AuditFace(
                id: index, time: ServerTime.words(entry.time, now: now), who: Self.who(entry.actor),
                what: what + (entry.count.map { $0 > 1 ? " · ×\($0)" : "" } ?? ""), outcome: outcome, refused: entry.outcome != "ok")
        }
    }

    public var empty: String {
        guard let log = list?.value, log.entries.isEmpty else { return "" }
        return Self.emptyLine
    }

    /// Who an entry names, as 10a says it.
    static func who(_ actor: AuditActor) -> String {
        switch actor.kind {
        case "local": "You, at this Mac"
        case "device": "Device \(actor.name ?? "")"
        case "app": "App \(actor.name ?? "")"
        case "admin": "The admin token"
        default: actor.name ?? actor.personName ?? actor.peer ?? actor.kind
        }
    }
}
