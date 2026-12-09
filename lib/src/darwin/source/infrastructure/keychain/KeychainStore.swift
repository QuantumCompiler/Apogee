import Foundation
import Security

/// The system Keychain as a credential store (GUI 7a): one generic-password
/// item per paired server, its account the server's id, under a service of
/// the build's own -- the composition root names it from the bundle's
/// identifier, so a development build's items are its own, never the
/// installed app's (GUI M18).
///
/// Each item is this device's alone: it is never synchronized, and asks the
/// "this device only" accessibility. Its value is the credential as JSON;
/// nothing of it is written anywhere else.
public struct KeychainStore: CredentialStore {
    /// `com.quantumcompiler.apogee.servers`, or the dev build's own.
    public let service: String

    public init(service: String) {
        self.service = service
    }

    private func query(for server: String) -> [String: Any] {
        [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: server,
            kSecAttrSynchronizable as String: false,
        ]
    }

    public func save(_ credential: ServerCredential, for server: String) throws {
        let value = try JSONEncoder().encode(credential)
        let update: [String: Any] = [
            kSecValueData as String: value,
            kSecAttrAccessible as String: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
        ]
        let status = SecItemUpdate(query(for: server) as CFDictionary, update as CFDictionary)
        if status == errSecItemNotFound {
            var item = query(for: server)
            item.merge(update) { _, new in new }
            item[kSecAttrLabel as String] = "Apogee server credential"
            try check(SecItemAdd(item as CFDictionary, nil), "saving")
        } else {
            try check(status, "saving")
        }
    }

    public func credential(for server: String) throws -> ServerCredential? {
        var item = query(for: server)
        item[kSecReturnData as String] = true
        item[kSecMatchLimit as String] = kSecMatchLimitOne
        var found: CFTypeRef?
        let status = SecItemCopyMatching(item as CFDictionary, &found)
        if status == errSecItemNotFound { return nil }
        try check(status, "reading")
        guard let data = found as? Data else {
            throw CredentialStoreError(status: 0, message: "the Keychain item for this server holds no data")
        }
        do {
            return try JSONDecoder().decode(ServerCredential.self, from: data)
        } catch {
            throw CredentialStoreError(status: 0, message: "the Keychain item for this server is not one Apogee wrote")
        }
    }

    public func delete(for server: String) throws {
        let status = SecItemDelete(query(for: server) as CFDictionary)
        if status == errSecItemNotFound { return }
        try check(status, "deleting")
    }

    private func check(_ status: OSStatus, _ doing: String) throws {
        guard status != errSecSuccess else { return }
        let said = SecCopyErrorMessageString(status, nil) as String? ?? "status \(status)"
        throw CredentialStoreError(status: status, message: "the Keychain refused \(doing) the server's credential: \(said)")
    }
}
