import BusinessConnections
import DataConnections
import Foundation
import InfrastructureConnection
import Observation

/// Settings › Connections (GUI 7a): This Mac and the paired servers -- paired
/// by a code and an address or by a QR code, tested, used, opened in a window
/// of their own and forgotten -- over the app's `Connections`.
///
/// SwiftUI-free (ADR 0002). The device token never passes through it: the
/// pairing exchange hands it from the server's answer to the Keychain, below
/// this layer.
@MainActor
@Observable
public final class ConnectionsSettings {
    /// One row of the list: This Mac (`id` nil) or a paired server.
    public struct Row: Equatable, Identifiable, Sendable {
        public let serverID: String?
        public let name: String
        public let detail: String
        public let inUse: Bool
        public var id: String { serverID ?? "this-mac" }
    }

    /// The pair sheet's two ways.
    public enum Way: String, CaseIterable, Identifiable, Sendable {
        case code
        case qr
        public var id: String { rawValue }
        public var title: String { self == .code ? "Code" : "QR code" }
    }

    /// Where the pair sheet stands.
    public enum Step: Equatable, Sendable {
        /// The code and address, or a QR code, being given.
        case entering
        /// Reaching the server, or exchanging the code.
        case working(String)
        /// The server answered: its name and the pin's first groups, for the
        /// person to compare before they agree.
        case confirming(name: String, pinGroups: String)
    }

    // MARK: - State

    public private(set) var rows: [Row] = []
    /// The line under a server's row after Test, by its id.
    public private(set) var tested: [String: String] = [:]
    /// Whether a test of that row failed, so its line is drawn as a failure.
    public private(set) var testFailed: Set<String> = []
    /// The server a Forget… asks about.
    public var pendingForget: Row?

    /// Whether the pair sheet is open.
    public var pairing = false
    public var way: Way = .code
    public var code = ""
    public var address = ""
    public var port = String(PairingCode.defaultPort)
    /// What the QR code's image said: the offer read, for the sheet's line.
    public private(set) var scanned: PairingCode?
    public private(set) var step: Step = .entering
    /// Why the last step did not go through, in the person's words.
    public private(set) var refusal: String?

    private let connections: Connections
    private var offered: Connections.Offered?
    /// The name this Mac offers the server for itself, asked when it pairs.
    private let deviceName: @MainActor () -> String
    private let formatter: DateFormatter

    /// Says a line in the toast.
    public var say: @MainActor (String) -> Void = { _ in }
    /// Uses a connection app-wide: the composition ends the session, finds
    /// the binary again on it, and hands every place the new one.
    public var use: @MainActor (ActiveConnection) -> Void = { _ in }
    /// Told after every reload: a pairing came or went (GUI 7b's This Mac
    /// pane follows it).
    public var reloaded: @MainActor () -> Void = {}
    /// Reads a QR code's text from an image: Vision's in the app, a test's own.
    public var readQR: @Sendable (URL) throws -> [String] = { try QRCodeReader.codes(in: $0) }

    public init(connections: Connections, deviceName: @autoclosure @escaping @MainActor () -> String = Host.current().localizedName ?? "Mac") {
        self.connections = connections
        self.deviceName = deviceName
        formatter = DateFormatter()
        formatter.dateStyle = .medium
        formatter.timeStyle = .none
        reload()
    }

    /// The rows read again from the connections.
    public func reload() {
        let active = connections.active
        rows =
            [Row(serverID: nil, name: "This Mac", detail: "The apogee on this Mac, over its pipes", inUse: active == .thisMac)]
            + connections.servers.map { server in
                let channel = server.channel.isEmpty ? "" : " · \(server.channel) channel"
                return Row(
                    serverID: server.id, name: server.name,
                    detail: "\(server.authority)\(channel) · paired \(formatter.string(from: server.pairedAt))",
                    inUse: active == .server(id: server.id))
            }
        reloaded()
    }

    /// Whether only This Mac is listed.
    public var nothingPaired: Bool { rows.count == 1 }

    /// The server in use, by name; `nil` on This Mac.
    public var serverInUse: String? { rows.first { $0.inUse && $0.serverID != nil }?.name }

    // MARK: - Acts

    /// Uses the row's connection app-wide.
    public func choose(_ row: Row) {
        let connection: ActiveConnection = row.serverID.map { .server(id: $0) } ?? .thisMac
        guard connection != connections.active else { return }
        connections.choose(connection)
        reload()
        use(connection)
        say(row.serverID == nil ? "Using This Mac" : "Using \(row.name)")
    }

    /// Reaches the server and reads its version and channel.
    public func test(_ row: Row) async {
        guard let id = row.serverID else { return }
        tested[id] = "Reaching \(row.name)…"
        testFailed.remove(id)
        switch await connections.test(id) {
        case .success(let said):
            tested[id] = "Reached \(row.name): apogee \(said.version), \(said.channel ?? "unnamed") channel"
        case .failure(let refusal):
            tested[id] = "Could not reach \(row.name): \(refusal)"
            testFailed.insert(id)
        }
    }

    /// Forgets the server the person confirmed.
    public func confirmForget(_ row: Row) {
        guard let id = row.serverID else { return }
        let wasInUse = row.inUse
        do {
            try connections.forget(id)
        } catch {
            say("Could not forget \(row.name): \(error)")
            return
        }
        if pendingForget?.id == row.id { pendingForget = nil }
        tested[id] = nil
        reload()
        if wasInUse { use(.thisMac) }
        say("Forgot \(row.name)")
    }

    /// What Forget… asks.
    public func forgetQuestion(_ row: Row) -> (title: String, message: String) {
        (
            "Forget \(row.name)?",
            "This Mac's token for \(row.name) is deleted from the Keychain. The server still lists this Mac until you run apogee devices revoke on it. To use it again, pair again."
        )
    }

    // MARK: - Pairing

    /// Opens the pair sheet, empty.
    public func beginPairing() {
        way = .code
        code = ""
        address = ""
        port = String(PairingCode.defaultPort)
        scanned = nil
        offered = nil
        step = .entering
        refusal = nil
        pairing = true
    }

    public func cancelPairing() {
        pairing = false
        step = .entering
        offered = nil
        refusal = nil
    }

    /// The offer the sheet holds now, or why it cannot be used.
    private var offer: Result<PairingCode, PairingCodeError>? {
        switch way {
        case .code: PairingCode.typed(code: code, host: address, port: port)
        case .qr: scanned.map { .success($0) }
        }
    }

    /// Whether Connect may be pressed.
    public var canConnect: Bool {
        guard case .entering = step else { return false }
        switch way {
        case .code: return !code.trimmingCharacters(in: .whitespaces).isEmpty && !address.trimmingCharacters(in: .whitespaces).isEmpty
        case .qr: return scanned != nil
        }
    }

    /// The QR line: what was read from the image.
    public var scannedLine: String? {
        guard let scanned, let first = scanned.addresses.first else { return nil }
        return "Read the code: \(first.contains(":") ? "[\(first)]" : first):\(scanned.port)"
    }

    /// Reads the QR code in the image at `url`.
    public func readImage(_ url: URL) {
        refusal = nil
        scanned = nil
        let texts: [String]
        do {
            texts = try readQR(url)
        } catch {
            refusal = "\(error)"
            return
        }
        guard !texts.isEmpty else {
            refusal = "No QR code was found in \(url.lastPathComponent). Take the picture again, closer and straight on."
            return
        }
        var last: PairingCodeError?
        for text in texts {
            switch PairingCode.scanned(text) {
            case .success(let offer):
                scanned = offer
                return
            case .failure(let error):
                last = error
            }
        }
        refusal = last?.description
    }

    /// Connect: the offer read, this Mac refused, the server reached and its
    /// name and pin shown -- nothing exchanged yet.
    public func connect() async {
        guard let offer else { return }
        switch offer {
        case .failure(let error):
            refusal = error.description
        case .success(let offer):
            refusal = nil
            step = .working("Reaching \(offer.addresses.first ?? "the server")…")
            switch await connections.identify(offer) {
            case .success(let offered):
                self.offered = offered
                step = .confirming(name: offered.identity.name, pinGroups: offered.pinGroups)
            case .failure(let refusal):
                self.refusal = refusal.description
                step = .entering
            }
        }
    }

    /// Pair, on the person's yes: the code exchanged, the channel checked,
    /// the credential kept, the sheet closed and the server listed.
    public func pair() async {
        guard let offered else { return }
        step = .working("Pairing with \(offered.identity.name)…")
        switch await connections.pair(offered, deviceName: deviceName()) {
        case .success(let server):
            pairing = false
            step = .entering
            self.offered = nil
            reload()
            say("Paired with \(server.name)")
        case .failure(let refusal):
            self.refusal = refusal.description
            self.offered = nil
            step = .entering
        }
    }
}
