import DataProtocol
import Foundation

/// The offer `devices pair --output-format json` prints (the CLI's 59a and
/// 62h's `device.pairing_offer`): the one document that carries a live code.
///
/// It lives in the pairing sheet's view-model alone, for the sheet's life,
/// made from the stdout of the `pair` that minted it, and is never persisted:
/// not `Codable`, never kept beside its document (whose `secret` it drops,
/// keeping only the QR payload's exact string to draw), and it never says
/// its code or payload when printed, dumped or interpolated (the CLI's
/// secrets invariant; GUI 10d).
public struct PairingTicket: Sendable, Equatable, CustomStringConvertible, CustomDebugStringConvertible,
    CustomReflectable
{
    /// The one-time code a person types on the other device.
    public let code: String
    /// The exact string the QR code encodes (62h); `nil` when the CLI minted
    /// no secret (`--no-qr`, or a binary before 62h).
    public let qrPayload: String?
    /// Where the other device connects: this Mac's addresses and the port.
    public let addresses: [String]
    public let port: Int
    /// The certificate pin the other device checks: public, not a secret.
    public let pin: String
    /// The CLI's expiry, as it printed it (UTC).
    public let expires: String
    /// The same, read as a time; `nil` when it does not parse.
    public let expiresAt: Date?
    /// The waiting pairing's id (62h): what the sheet reads back and cancels;
    /// empty from a binary before 62h.
    public let pendingID: String
    /// The name it will pair as, when one was given.
    public let name: String?

    /// The offer in `document`; `nil` for anything else.
    public init?(document: ReadDocument) {
        guard let object = document.object, object.hasSuffix("pairing_offer") else { return nil }
        let value = document.value
        guard let code = value["code"]?.stringValue else { return nil }
        self.code = code
        qrPayload = value["qr_payload"]?.stringValue
        addresses = (value["addresses"]?.arrayValue ?? []).compactMap(\.stringValue)
        port = value["port"]?.intValue ?? 0
        pin = value["pin"]?.stringValue ?? ""
        expires = value["expires_at"]?.stringValue ?? value["expires"]?.stringValue ?? ""
        expiresAt = Self.time(expires)
        pendingID = value["pending"]?["id"]?.stringValue ?? ""
        name = value["name"]?.stringValue
    }

    /// A time the CLI printed (`2026-12-08T09:36:05Z`).
    public static func time(_ text: String) -> Date? {
        ISO8601DateFormatter().date(from: text)
    }

    public var description: String { "PairingTicket(\(pendingID.isEmpty ? "no pending id" : pendingID), code withheld)" }
    public var debugDescription: String { description }
    public var customMirror: Mirror { Mirror(self, children: ["pendingID": pendingID, "expires": expires], displayStyle: .struct) }
}
