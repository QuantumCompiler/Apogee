import BusinessServer
import Foundation
import Observation

/// The pairing sheet (GUI 10d, drawn by 10a's `server:pair`): the one place a
/// code shows. Opening it runs `devices pair` in the window's queue; the
/// offer's code, its QR payload, the addresses, port and pin live here, for
/// the sheet's life alone, never in a list, a preference, a log line or the
/// console's history. While its code waits it reads `devices pending` back
/// every second (the item's default), up to the CLI's expiry, and turns to
/// "Paired as <name>" when the read-back shows it redeemed. Closing it
/// withdraws a code still waiting -- nobody can see it again -- and drops it
/// (SwiftUI-free, ADR 0002).
@MainActor
@Observable
public final class PairingViewModel {
    /// Where the sheet stands.
    public enum Step: Sendable, Equatable {
        /// `devices pair` asked; nothing minted yet.
        case asking
        /// The code shown, waiting to be redeemed.
        case waiting
        /// Redeemed, as the name it paired as.
        case paired(String)
        /// Ended without pairing: cancelled, burned or expired, in words.
        case ended(String)
        /// `pair` refused or failed, in the CLI's words.
        case failed(String)
        /// A binary without `devices pair`: the fallback line.
        case older
        /// Closed: the code is gone.
        case closed
    }

    public private(set) var step: Step = .asking
    /// The offer, while the sheet is open. Private: the view reads its parts.
    private var ticket: PairingTicket?
    private weak var window: ServerWindowViewModel?
    private var polling: Task<Void, Never>?
    /// The member the device pairs for (63a's `--for`, GUI 10c); `nil` for the owner's.
    public let person: String?

    init(window: ServerWindowViewModel, person: String? = nil) {
        self.window = window
        self.person = person
    }

    /// The sheet's title: whose device it pairs.
    public var title: String { person.map { "Pair a device for \($0)" } ?? "Pair a device" }

    public static let olderLine = "This apogee doesn’t pair devices yet: devices pair arrives with apogee 0.2.3."
    public static let waitingWords =
        "On the other device, open Settings › Connections › Pair…, then type this code or show it the QR code. This sheet turns when apogee says the pairing is redeemed."
    public static let noQRLine = "This apogee draws no QR code yet: type the code on the other device."
    public static let expiredLine = "Expired: close this and pair again."

    // MARK: - What the sheet draws

    /// The code to type, while the sheet shows one.
    public var code: String? { ticket?.code }
    /// The exact string the QR code encodes; `nil` when the CLI minted none.
    public var qrPayload: String? { ticket?.qrPayload }
    /// Where the other device connects: the addresses and the port.
    public var whereLine: String {
        guard let ticket else { return "" }
        return (ticket.addresses.isEmpty ? "this Mac" : ticket.addresses.joined(separator: ", ")) + " · port \(ticket.port)"
    }
    /// The certificate pin the other device checks.
    public var pin: String { ticket?.pin ?? "" }

    /// The expiry counted down from the CLI's own, at `now`.
    public func expiryWords(at now: Date) -> String {
        guard let expires = ticket?.expiresAt else { return ticket.map { "Expires \($0.expires)" } ?? "" }
        let left = max(0, Int(expires.timeIntervalSince(now).rounded()))
        return left == 0 ? Self.expiredLine : String(format: "Expires in %d:%02d", left / 60, left % 60)
    }

    /// The line under the code: what to do, Paired as, how it ended, or why not.
    public var words: String {
        switch step {
        case .asking: "Asking apogee for a code…"
        case .waiting: Self.waitingWords
        case .paired(let name): "Paired as \(name)."
        case .ended(let words), .failed(let words): words
        case .older: Self.olderLine
        case .closed: ""
        }
    }

    /// Whether the sheet's button is Done (paired) rather than Cancel.
    public var isPaired: Bool {
        if case .paired = step { true } else { false }
    }

    // MARK: - Its life

    /// `devices pair`, in its turn; then the read-back.
    func start() async {
        guard let window, let binary = await window.found() else {
            step = .failed("This Mac's apogee wasn't found, so it can't pair a device.")
            return
        }
        let reader = ServerReader(runner: window.runner, binary: binary.url)
        let person = person
        let read = await window.inTurn { await reader.pair(for: person) }
        guard step == .asking else {
            // Closed while the code was minted: nobody saw it, so it is withdrawn at once.
            if case .read(let minted) = read, !minted.pendingID.isEmpty, window.offers("devices", "pending") {
                await window.change(ServerVerbs.cancel(minted.pendingID), readBack: window.devicesAndApps)
            }
            return
        }
        switch read {
        case .read(let ticket):
            self.ticket = ticket
            step = .waiting
            await window.devices.read()
            poll(reader)
        case .older:
            step = .older
        case .failed(let words):
            step = .failed("That didn't work: \(words)")
        }
    }

    /// Reads `devices pending` back every second while the code waits, and
    /// stops at its end, its expiry, or the sheet's close.
    private func poll(_ reader: ServerReader) {
        guard let id = ticket?.pendingID, !id.isEmpty, let window else { return }
        let interval = window.pairingInterval
        polling = Task { [weak self] in
            while !Task.isCancelled {
                try? await Task.sleep(for: interval)
                guard !Task.isCancelled, let self, self.step == .waiting else { return }
                if let expires = self.ticket?.expiresAt, let now = self.window?.now(), now >= expires {
                    self.step = .ended(Self.expiredLine)
                    return
                }
                guard case .read(let pairings) = await reader.pending(), self.step == .waiting else { continue }
                guard let row = pairings.row(id) else { continue }
                switch row.state {
                case "waiting": continue
                case "redeemed", "paired":
                    self.step = .paired(row.pairedAs ?? row.name)
                    await self.window?.devicesAndApps()
                case "cancelled": self.step = .ended("This code was withdrawn: close this and pair again.")
                case "burned": self.step = .ended("Too many wrong tries burned this code: close this and pair again.")
                case "expired": self.step = .ended(Self.expiredLine)
                default: self.step = .ended("This code ended (\(row.state)): close this and pair again.")
                }
                return
            }
        }
    }

    /// Its read-back stopped (the window closed), the code kept until the sheet closes.
    func stop() {
        polling?.cancel()
        polling = nil
    }

    /// The sheet closed: its read-back stopped, a code still waiting
    /// withdrawn in its turn, and the offer dropped.
    func close() async {
        stop()
        let waiting = step == .waiting ? ticket?.pendingID : nil
        ticket = nil
        step = .closed
        if let id = waiting, !id.isEmpty, let window, window.offers("devices", "pending") {
            await window.change(ServerVerbs.cancel(id), words: { _ in "The code was withdrawn: nothing paired." }, readBack: window.devicesAndApps)
        }
    }
}

/// An app's scope beside what it asked for (GUI 10d, 10a's `server:scope`):
/// part by part, each item it may use with a way to take it away, what it
/// asks for beyond that, Grant what it asked for, and an item added -- each
/// `apps scope NAME --allow|--deny ITEM` or `--grant-requested`, run in the
/// window's queue and read back (SwiftUI-free, ADR 0002).
@MainActor
@Observable
public final class ScopeEditorViewModel {
    /// One part's row.
    public struct PartRow: Sendable, Equatable, Identifiable {
        public let part: AppScope.Part
        public let allowed: [String]
        public let asks: [String]

        public var id: String { part.rawValue }
        public var title: String { part.words }
    }

    public let app: String
    private weak var window: ServerWindowViewModel?

    init(window: ServerWindowViewModel, app: String) {
        self.window = window
        self.app = app
    }

    private var paired: PairedApp? { window?.apps.app(app) }

    /// Under its name: its device, and whose it is.
    public var subtitle: String {
        guard let paired else { return "" }
        return "on \(paired.device) · \(paired.person)’s"
    }

    public var rows: [PartRow] {
        guard let paired else { return [] }
        return AppScope.Part.allCases.map { PartRow(part: $0, allowed: paired.scope[$0], asks: paired.asksFor[$0]) }
    }

    /// The ceiling, in 10a's words: the owner's app has none but what is
    /// approved; a member's is their access, as People last read it (GUI 10c).
    public var ceiling: String {
        guard let paired else { return "" }
        guard paired.person != "Owner" else { return "The owner’s app: nothing caps it but what you approve." }
        guard let access = window?.people.list?.value?.person(paired.person)?.access else {
            return "It can never pass \(paired.person)’s access."
        }
        return "It can never pass \(paired.person)’s access: \(access.words)."
    }

    /// What its scope holds beyond its person's access (63a), struck through; empty when nothing.
    public var beyond: String {
        guard let paired, !paired.beyond.isEmpty else { return "" }
        return "Beyond \(paired.person)’s access: \(paired.beyond.words)"
    }

    /// Whether it asks for anything it does not have: Grant is offered.
    public var canGrant: Bool { paired?.asksMore ?? false }

    /// The app is gone (revoked or renamed elsewhere): the sheet says so.
    public var gone: Bool { window?.apps.list?.value != nil && paired == nil }

    /// Grant what it asked for at its pairing.
    public func grant() async {
        await window?.change(ServerVerbs.grantRequested(app), readBack: window?.devicesAndApps)
    }

    /// `entry` of `part` added, typed: trimmed, and nothing run when empty.
    public func add(_ part: AppScope.Part, _ entry: String) async {
        let entry = entry.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !entry.isEmpty, paired?.scope[part].contains(entry) != true else { return }
        await window?.change(ServerVerbs.scope(app, allow: part.item(entry)), readBack: window?.devicesAndApps)
    }

    /// `entry` of `part` taken away, as listed.
    public func remove(_ part: AppScope.Part, _ entry: String) async {
        await window?.change(ServerVerbs.scope(app, deny: part.item(entry)), readBack: window?.devicesAndApps)
    }
}
