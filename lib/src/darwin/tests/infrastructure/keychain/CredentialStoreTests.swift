import Foundation
import InfrastructureKeychain
import Testing

@Suite("CredentialStore")
struct CredentialStoreTests {
    let credential = ServerCredential(token: "apd_" + String(repeating: "f", count: 64), pin: "sha256//pin")

    @Test("kept by server, read back, deleted; deleting what is not there is no error")
    func keeps() throws {
        let store = MemoryCredentialStore()
        try store.save(credential, for: "one")
        #expect(try store.credential(for: "one") == credential)
        #expect(try store.credential(for: "two") == nil)
        try store.delete(for: "one")
        try store.delete(for: "one")
        #expect(store.servers.isEmpty)
    }

    @Test("a credential says its pin, never its token -- in a log line, an interpolation or a dump")
    func neverSaysTheToken() {
        var dumped = ""
        dump(credential, to: &dumped)
        let said = ["\(credential)", String(describing: credential), String(reflecting: credential), dumped]
        for text in said {
            #expect(!text.contains("apd_"), "\(text)")
            #expect(text.contains("sha256//pin") || text.contains("ServerCredential"))
        }
    }

    @Test("the Keychain store names its service: a dev build's items are its own")
    func service() {
        #expect(KeychainStore(service: "com.quantumcompiler.apogee.dev.servers").service == "com.quantumcompiler.apogee.dev.servers")
    }
}
