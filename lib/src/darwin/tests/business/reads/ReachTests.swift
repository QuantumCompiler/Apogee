import BusinessReads
import Foundation
import Testing

/// Where a place's commands run (GUI 7c): this Mac for a file URL, a server
/// for 7a's handle -- and the words for an act a server cannot do.
@Suite("Reach")
struct ReachTests {
    @Test("a file URL is this Mac, a server's handle a server, and no binary this Mac")
    func reach() {
        #expect(Reach(binary: URL(fileURLWithPath: "/Users/me/.local/bin/apogee")) == .thisMac)
        #expect(Reach(binary: URL(string: "apogee-server://studio")!) == .server)
        #expect(Reach(binary: nil) == .thisMac)
        #expect(Reach.server.onServer)
        #expect(!Reach.thisMac.onServer)
    }

    @Test("a refusal names the server's version only where that is the reason")
    func refusalWords() {
        let media = NotOnServer(reason: NotOnServer.mediaList, version: "0.2.4")
        #expect(media.text.hasPrefix("This server doesn't list its media yet"))
        #expect(media.text.hasSuffix("(it runs apogee 0.2.4)."))
        let finder = NotOnServer(reason: NotOnServer.showInFinder)
        #expect(finder.text == "Show in Finder is this Mac's: the file is on the server, not here.")
        #expect(!NotOnServer(reason: NotOnServer.addKey).text.contains("sk-"), "no key in the words")
    }

    @Test("every reason is a sentence of its own, never empty")
    func reasons() {
        for reason in [
            NotOnServer.showInFinder, NotOnServer.addKey, NotOnServer.editDefinition, NotOnServer.mediaList,
            NotOnServer.addedFolder, NotOnServer.taskFolderOnMac, NotOnServer.playback, NotOnServer.binaryOverride,
        ] {
            #expect(!reason.isEmpty)
            #expect(reason.first?.isLowercase == true, "a reason continues a sentence: \(reason)")
        }
    }
}
