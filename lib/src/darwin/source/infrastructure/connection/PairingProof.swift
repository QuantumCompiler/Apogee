import CryptoKit
import Foundation

/// The proof a device sends `POST /v1/pair` (the CLI's 59a): that it holds
/// the code, bound to the certificate it saw.
///
/// `proof = HMAC-SHA256(key = verifier, message = pin)`, lower-case hex,
/// where `verifier` is the SHA-256 (lower-case hex) of the code's normal form
/// -- upper-cased, dashes and spaces dropped, `O` read as `0` and `I`/`L` as
/// `1` -- or of the QR code's `secret`, normalized the same way. A relay that
/// presents another certificate pins differently, so its proof fails.
public enum PairingProof {
    /// The code's normal form, as the server reads it.
    public static func normalForm(_ code: String) -> String {
        var out = ""
        for raw in code where raw != "-" && raw != " " {
            var c = Character(raw.uppercased())
            if c == "O" {
                c = "0"
            } else if c == "I" || c == "L" {
                c = "1"
            }
            out.append(c)
        }
        return out
    }

    /// The SHA-256, lower-case hex, of the code's normal form.
    public static func verifier(_ code: String) -> String {
        hex(SHA256.hash(data: Data(normalForm(code).utf8)))
    }

    /// The proof for `code` (or a QR code's secret) bound to `pin`.
    public static func proof(code: String, pin: String) -> String {
        let key = SymmetricKey(data: Data(verifier(code).utf8))
        return hex(HMAC<SHA256>.authenticationCode(for: Data(pin.utf8), using: key))
    }

    private static func hex<D: Sequence>(_ digest: D) -> String where D.Element == UInt8 {
        digest.map { String(format: "%02x", $0) }.joined()
    }
}
