import Testing

@testable import PresentationShell

/// The toolbar's connection indicator and the places that stay this Mac's
/// own while a server is in use (GUI 7a).
@Suite("Shell: the connection (GUI 7a)")
struct ConnectionStateTests {
    let choices = [
        ConnectionState.Choice(serverID: nil, name: "This Mac", inUse: false),
        ConnectionState.Choice(serverID: "studio", name: "studio.local", inUse: true),
    ]

    @Test("the indicator says which connection, and a lost server in words")
    func indicator() {
        let mac = ConnectionState(name: "This Mac", kind: .thisMac, choices: choices)
        #expect(mac.label == "This Mac" && mac.symbol == "laptopcomputer")
        let server = ConnectionState(name: "studio.local", kind: .server, choices: choices)
        #expect(server.label == "studio.local" && server.symbol == "server.rack")
        let lost = ConnectionState(name: "studio.local", kind: .unreachable, choices: choices)
        #expect(lost.label == "studio.local — unreachable" && lost.symbol == "exclamationmark.triangle")
        #expect(server.servers.map(\.name) == ["studio.local"])
    }

    @Test("Video and Voice say they are this Mac's own while a server is in use; every other place shows its screen")
    func localOnly() {
        let mac = ConnectionState(name: "This Mac", kind: .thisMac, choices: choices)
        let server = ConnectionState(name: "studio.local", kind: .server, choices: choices)
        let lost = ConnectionState(name: "studio.local", kind: .unreachable, choices: choices)
        for destination in Destination.allCases {
            #expect(mac.localOnly(destination) == nil)
            #expect((server.localOnly(destination) != nil) == [.video, .voice].contains(destination))
            #expect((lost.localOnly(destination) != nil) == [.video, .voice].contains(destination))
        }
        #expect(server.localOnly(.voice)?.hasPrefix("Voice works with files on this Mac. While studio.local is in use") == true)
        #expect(server.localOnly(.video)?.hasPrefix("Video and Compose work with files on this Mac.") == true)
    }

    @Test("the shell holds no connection until the composition sets one")
    @MainActor
    func noneUntilPaired() {
        let shell = ShellPreview.shell()
        #expect(shell.connection == nil)
    }
}
