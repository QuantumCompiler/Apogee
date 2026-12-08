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

    @Test("the shell holds no connection until the composition sets one")
    @MainActor
    func noneUntilPaired() {
        let shell = ShellPreview.shell()
        #expect(shell.connection == nil)
    }
}
