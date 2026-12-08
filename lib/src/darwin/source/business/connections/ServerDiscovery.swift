import DataDiscovery
import Foundation
import InfrastructureProcess

/// What stands in for `BinaryDiscovery` while the active connection is a
/// paired server (GUI 7a): the server's own `apogee version`, run through its
/// command door, held to the build's channel -- a dev build drives a dev
/// server, the release app a release one -- and found as the server's
/// handle, which every place is then given as its binary.
public struct ServerDiscovery: Sendable {
    private let spawner: any ChildSpawner
    private let timeout: Duration

    public init(spawner: any ChildSpawner, timeout: Duration = .seconds(20)) {
        self.spawner = spawner
        self.timeout = timeout
    }

    /// The server `server` (its handle and name) on `channel`.
    public func locate(server id: String, name: String, channel: InstallChannel) async -> DiscoveryOutcome {
        let handle = ConnectionHandle.url(for: id)
        switch await version(handle) {
        case .failure(let reason):
            return .unreachable(server: name, reason: reason.text)
        case .success(let said):
            if let refusal = Self.channelRefusal(server: name, reported: said.channel, app: channel) {
                return .unreachable(server: name, reason: refusal)
            }
            return .found(
                FoundBinary(url: handle, source: .server, version: said.version, versionLine: said.line), skipped: [])
        }
    }

    /// What `apogee version` said: its first line, its version, its channel.
    public struct Said: Sendable, Equatable {
        public let line: String
        public let version: String
        /// `release`, `dev`, `test` -- or `nil` from a server that did not say.
        public let channel: String?
    }

    struct Reason: Error {
        let text: String
    }

    /// The server's `apogee version`, read.
    public func said(by id: String) async -> Result<Said, any Error> {
        await version(ConnectionHandle.url(for: id)).mapError { $0 as any Error }
    }

    private func version(_ handle: URL) async -> Result<Said, Reason> {
        let run: CapturedRun
        do {
            run = try await spawner.capture(
                ChildCommand(executable: handle, arguments: ["version"]), timeout: timeout, stdoutLimit: 64 * 1024)
        } catch {
            return .failure(Reason(text: "\(error)"))
        }
        if run.timedOut { return .failure(Reason(text: "it did not answer within \(timeout)")) }
        guard run.exit.succeeded else {
            return .failure(Reason(text: run.stderrTail.lastLine ?? run.exit.description))
        }
        guard let said = Self.read(run.stdout) else {
            return .failure(Reason(text: "its `version` did not print Apogee's version line"))
        }
        return .success(said)
    }

    /// `apogee version`'s text read: `apogee 0.2.4 (…)` first, and the
    /// `channel: <name>` line the CLI bakes into every binary.
    public static func read(_ stdout: String) -> Said? {
        let lines = stdout.split(separator: "\n").map(String.init)
        guard let first = lines.first else { return nil }
        let words = first.split(separator: " ")
        guard words.count >= 2, words[0] == "apogee" else { return nil }
        let channel = lines.first { $0.hasPrefix("channel: ") }.map { String($0.dropFirst("channel: ".count)).trimmingCharacters(in: .whitespaces) }
        return Said(line: first, version: String(words[1]), channel: channel)
    }

    /// Why `app` will not drive a server that reported `reported`, or `nil`
    /// when it will: a dev build pairs only with `channel: dev`, the release
    /// app only with `channel: release`, and any other -- `test` included,
    /// or none said -- is refused, the refusal naming it.
    public static func channelRefusal(server: String, reported: String?, app: InstallChannel) -> String? {
        let wanted = app == .dev ? "dev" : "release"
        guard reported != wanted else { return nil }
        let appName = app == .dev ? "Apogee Dev" : "Apogee"
        let serve = app == .dev ? "apogee-dev serve" : "apogee serve"
        let said = reported.map { "is on the \($0) channel" } ?? "did not say which channel it is on"
        return "\(server) \(said). \(appName) pairs only with a \(wanted) server (\(serve))."
    }
}
