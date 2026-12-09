import Foundation

/// A pairing offer, in either of the two forms the server's
/// `apogee devices pair` gives it (the CLI's 59a; GUI 7a), decoded. The
/// phones' camera scan reads the same QR payload (8b, 9a).
public enum PairingCode: Sendable, Equatable {
    /// The typed code -- `XXXXX-XXXXX`, Crockford base32 -- with the address
    /// and port the person entered beside it. The pin is learned from the
    /// server, shown in its first groups for the person to compare.
    case typed(code: String, host: String, port: Int)
    /// The QR code's payload: the server's addresses, its port, its pin and
    /// the 130-bit secret that stands in for the code. The pin is checked
    /// against the server's own, so nothing is left to compare by eye.
    case scanned(addresses: [String], port: Int, pin: String, secret: String)

    /// What the proof is made from: the code, or the QR code's secret.
    public var code: String {
        switch self {
        case .typed(let code, _, _): code
        case .scanned(_, _, _, let secret): secret
        }
    }

    public var port: Int {
        switch self {
        case .typed(_, _, let port), .scanned(_, let port, _, _): port
        }
    }

    /// The addresses to try, first to last.
    public var addresses: [String] {
        switch self {
        case .typed(_, let host, _): [host]
        case .scanned(let addresses, _, _, _): addresses
        }
    }

    /// The pin the offer itself carries, the QR code's; `nil` for a typed code.
    public var pin: String? {
        if case .scanned(_, _, let pin, _) = self { pin } else { nil }
    }

    /// The port `serve` listens on unless told otherwise.
    public static let defaultPort = 8080

    /// The characters a typed code's normal form is made of: Crockford's
    /// base32, with `O`, `I` and `L` read as `0` and `1`.
    static let alphabet = Set("0123456789ABCDEFGHJKMNPQRSTVWXYZ")

    /// A typed code, its address and port as the person entered them, or why
    /// they cannot pair.
    public static func typed(code: String, host: String, port: String) -> Result<PairingCode, PairingCodeError> {
        var normal = ""
        for raw in code.uppercased() where raw != "-" && raw != " " {
            normal.append(raw == "O" ? "0" : raw == "I" || raw == "L" ? "1" : raw)
        }
        guard normal.count == 10, normal.allSatisfy(alphabet.contains) else {
            return .failure(.code("A pairing code is ten letters and digits, like K7M2Q-8XR4T: \(code.isEmpty ? "none was given" : "this one isn't")"))
        }
        let address = host.trimmingCharacters(in: .whitespacesAndNewlines)
            .trimmingCharacters(in: CharacterSet(charactersIn: "[]"))
        guard !address.isEmpty, !address.contains(" "), !address.contains("/") else {
            return .failure(.address("Give the server's address: its name or its IP address, as apogee devices pair printed it"))
        }
        let trimmed = port.trimmingCharacters(in: .whitespaces)
        guard let number = trimmed.isEmpty ? defaultPort : Int(trimmed), (1...65535).contains(number) else {
            return .failure(.port("The port is a number from 1 to 65535: \(port) isn't"))
        }
        return .success(.typed(code: code, host: address, port: number))
    }

    /// The QR code's text -- `{"apogee_pair":1,"addresses":[…],"port":N,"pin":"sha256//…","secret":"…"}`
    /// -- or why it is not a pairing offer this app reads.
    public static func scanned(_ text: String) -> Result<PairingCode, PairingCodeError> {
        guard let object = (try? JSONSerialization.jsonObject(with: Data(text.utf8))) as? [String: Any],
            object["apogee_pair"] != nil
        else {
            return .failure(.qr("That QR code is not an Apogee pairing code: run apogee devices pair on the server and read the code it draws"))
        }
        guard (object["apogee_pair"] as? Int) == 1 else {
            return .failure(.qr("That pairing code is of a newer kind than this app reads: update the app"))
        }
        guard let addresses = object["addresses"] as? [String], !addresses.isEmpty,
            let port = object["port"] as? Int, (1...65535).contains(port),
            let pin = object["pin"] as? String, pin.hasPrefix("sha256//"),
            let secret = object["secret"] as? String, !secret.isEmpty
        else {
            return .failure(.qr("That pairing code is missing its addresses, port, pin or secret"))
        }
        return .success(.scanned(addresses: addresses, port: port, pin: pin, secret: secret))
    }
}

/// Why an offer cannot be used, said to the person, with the field it is about.
public enum PairingCodeError: Error, Equatable, CustomStringConvertible {
    case code(String)
    case address(String)
    case port(String)
    case qr(String)

    public var description: String {
        switch self {
        case .code(let said), .address(let said), .port(let said), .qr(let said): said
        }
    }
}
