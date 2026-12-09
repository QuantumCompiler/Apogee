import BusinessDevice
import DataPreferences
import Foundation
import Testing

@Suite("Which folders may be granted (GUI 7b)")
struct GrantRuleTests {
    @Test("the file system's root, the home folder, and a folder holding or inside an Apogee home are refused, each saying why")
    func refused() throws {
        let sandbox = try Sandbox()
        func refusal(_ folder: URL) -> String? {
            GrantRule.refusal(folder: folder, home: sandbox.home, apogeeHomes: sandbox.apogeeHomes)
        }
        #expect(refusal(URL(fileURLWithPath: "/"))?.contains("the file system's root") == true)
        #expect(refusal(sandbox.home)?.contains("is the home folder") == true)
        #expect(refusal(sandbox.home.appendingPathComponent("."))?.contains("is the home folder") == true)
        // A folder holding the home, and so its Apogee home.
        let above = sandbox.home.deletingLastPathComponent()
        #expect(refusal(above)?.contains(".apogee") == true)
        // The Apogee home itself, and a folder inside it.
        let inside = sandbox.home.appendingPathComponent(".apogee/secrets")
        try FileManager.default.createDirectory(at: inside, withIntermediateDirectories: true)
        #expect(refusal(sandbox.home.appendingPathComponent(".apogee"))?.contains("where its secrets are") == true)
        #expect(refusal(inside)?.contains("where its secrets are") == true)
        // The dev channel's home too, even before it exists.
        #expect(refusal(sandbox.home.appendingPathComponent(".apogee-dev/x")) != nil)
        // Each says what to do instead.
        #expect(refusal(sandbox.home)?.hasSuffix("grant a project folder") == true)
    }

    @Test("a project folder may be granted; a link into the Apogee home is judged by where it leads")
    func allowed() throws {
        let sandbox = try Sandbox()
        #expect(GrantRule.refusal(folder: sandbox.project, home: sandbox.home, apogeeHomes: sandbox.apogeeHomes) == nil)
        let link = sandbox.project.appendingPathComponent("sneaky")
        try FileManager.default.createSymbolicLink(at: link, withDestinationURL: sandbox.home.appendingPathComponent(".apogee"))
        #expect(GrantRule.refusal(folder: link, home: sandbox.home, apogeeHomes: sandbox.apogeeHomes) != nil)
        // A name alike is not inside: `.apogee-old` is its own folder.
        let alike = sandbox.home.appendingPathComponent(".apogee-old")
        try FileManager.default.createDirectory(at: alike, withIntermediateDirectories: true)
        #expect(GrantRule.refusal(folder: alike, home: sandbox.home, apogeeHomes: sandbox.apogeeHomes) == nil)
    }
}

@Suite("The grant book (GUI 7b)")
struct DeviceGrantBookTests {
    @Test("a grant is added once per server and folder, found by both, and revoked by its id, its watchers told at once")
    func book() {
        let preferences = Preferences(store: MemoryStore())
        let book = DeviceGrantBook(preferences: preferences)
        let grant = book.add(server: "S1", folder: "/p")
        #expect(book.add(server: "S1", folder: "/p") == grant)
        _ = book.add(server: "S2", folder: "/p")
        #expect(book.grants.count == 2 && preferences.deviceGrants.count == 2)
        #expect(book.held(server: "S1", folder: "/p") == grant)
        #expect(book.held(server: "S1", folder: "/q") == nil)
        let told = MutexBox<[String]>([])
        let watch = book.watch(grant.id) { told.append("revoked") }
        book.revoke(grant.id)
        #expect(told.value == ["revoked"])
        #expect(book.held(server: "S1", folder: "/p") == nil && book.grants.count == 1)
        book.revoke(grant.id)
        #expect(told.value == ["revoked"], "a watcher is told once")
        _ = watch
    }
}
