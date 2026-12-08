import CryptoKit
import Foundation

/// A certificate's pin, as the CLI's 59a writes it: `sha256//` and the
/// base64 of the SHA-256 of its public key's SubjectPublicKeyInfo -- exactly
/// what `curl --pinnedpubkey` checks, whatever the key's kind.
public enum CertificatePin {
    /// The prefix every pin carries.
    public static let prefix = "sha256//"

    /// The pin of a DER-encoded X.509 certificate, or `nil` when it is not one.
    public static func pin(ofCertificate der: Data) -> String? {
        guard let spki = subjectPublicKeyInfo(in: der) else { return nil }
        return prefix + Data(SHA256.hash(data: spki)).base64EncodedString()
    }

    /// The pin's first `groups` groups of four characters after its prefix,
    /// spaced -- `sha256//9ndc 7uEk ofq0` -- for a person to compare with the
    /// server's start line.
    public static func firstGroups(of pin: String, groups: Int = 3) -> String {
        let body = pin.hasPrefix(prefix) ? String(pin.dropFirst(prefix.count)) : pin
        var parts: [String] = []
        var rest = Substring(body)
        while parts.count < groups, !rest.isEmpty {
            parts.append(String(rest.prefix(4)))
            rest = rest.dropFirst(4)
        }
        return prefix + parts.joined(separator: " ") + (rest.isEmpty ? "" : " …")
    }

    /// The SubjectPublicKeyInfo's whole encoding inside a certificate:
    /// Certificate → tbsCertificate → [0] version (optional), serial,
    /// signature, issuer, validity, subject, then the key.
    static func subjectPublicKeyInfo(in der: Data) -> Data? {
        let bytes = [UInt8](der)
        guard let certificate = element(bytes, at: 0), certificate.tag == 0x30,
            let tbs = element(bytes, at: certificate.contentStart), tbs.tag == 0x30
        else { return nil }
        var at = tbs.contentStart
        guard var field = element(bytes, at: at) else { return nil }
        if field.tag == 0xA0 {  // [0] EXPLICIT version
            at = field.end
            guard let next = element(bytes, at: at) else { return nil }
            field = next
        }
        // serial, signature, issuer, validity, subject
        for _ in 0..<5 {
            guard let skipped = element(bytes, at: at), skipped.end <= tbs.end else { return nil }
            at = skipped.end
        }
        guard let key = element(bytes, at: at), key.tag == 0x30, key.end <= tbs.end else { return nil }
        return Data(bytes[at..<key.end])
    }

    /// One DER element at `at`: its tag, where its content starts, and where it ends.
    private static func element(_ bytes: [UInt8], at: Int) -> (tag: UInt8, contentStart: Int, end: Int)? {
        guard at + 1 < bytes.count else { return nil }
        let tag = bytes[at]
        var length = Int(bytes[at + 1])
        var start = at + 2
        if length & 0x80 != 0 {
            let count = length & 0x7F
            guard count > 0, count <= 4, start + count <= bytes.count else { return nil }
            length = 0
            for byte in bytes[start..<start + count] { length = length << 8 | Int(byte) }
            start += count
        }
        let end = start + length
        guard end <= bytes.count else { return nil }
        return (tag, start, end)
    }
}
