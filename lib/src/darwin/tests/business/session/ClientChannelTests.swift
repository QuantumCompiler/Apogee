import BusinessSession
import DataDiscovery
import Foundation
import Synchronization
import InfrastructureProcess
import Testing

/// A home of its own with both CLIs put where their channels install them,
/// each a script answering `version` as its channel's binary does.
private final class BothChannelsHome {
    let url: URL

    init() throws {
        url = FileManager.default.temporaryDirectory.appendingPathComponent("apogee-channels-\(UUID().uuidString)")
        let bin = url.appendingPathComponent(".local/bin")
        try FileManager.default.createDirectory(at: bin, withIntermediateDirectories: true)
        for (name, line) in [
            ("apogee", "apogee 0.2.0 (b54b25e9, 2026-10-31, macos-arm64)"),
            ("apogee-dev", "apogee 0.2.1 (7ff12a0d, 2026-11-21, macos-arm64)"),
        ] {
            let file = bin.appendingPathComponent(name)
            try "#!/bin/sh\necho \"\(line)\"\n".write(to: file, atomically: true, encoding: .utf8)
            try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: file.path)
        }
    }

    deinit { try? FileManager.default.removeItem(at: url) }

    func client(_ channel: InstallChannel?) -> ApogeeClient {
        let identity = ClientIdentity(name: "Apogee", version: "test")
        guard let channel else {
            return ApogeeClient(identity: identity, spawner: ProcessSpawner(), binaryOverride: { nil }, home: url)
        }
        return ApogeeClient(
            identity: identity, spawner: ProcessSpawner(), binaryOverride: { nil }, home: url, children: nil,
            channel: channel)
    }
}

@Suite("The client's channel (GUI M18)", .timeLimit(.minutes(1)))
struct ClientChannelTests {
    @Test("a dev-channel client locates apogee-dev with both CLIs installed")
    func devClient() async throws {
        let home = try BothChannelsHome()
        let client = home.client(.dev)
        #expect(client.channel == .dev)
        guard case .found(let found, _) = await client.locateBinary() else {
            Issue.record("not found")
            return
        }
        #expect(found.url.lastPathComponent == "apogee-dev")
        #expect(found.version == "0.2.1")
    }

    @Test("a release-channel client locates the release binary, and is what a client named no channel is")
    func releaseClient() async throws {
        let home = try BothChannelsHome()
        for client in [home.client(.release), home.client(nil)] {
            #expect(client.channel == .release)
            guard case .found(let found, _) = await client.locateBinary() else {
                Issue.record("not found")
                return
            }
            #expect(found.url.lastPathComponent == "apogee")
            #expect(found.version == "0.2.0")
        }
    }

    @Test("the dev client's override is its own: taken ahead of apogee-dev")
    func devOverride() async throws {
        let home = try BothChannelsHome()
        let override = home.url.appendingPathComponent(".local/bin/apogee")
        let client = ApogeeClient(
            identity: ClientIdentity(name: "Apogee", version: "test"), spawner: ProcessSpawner(), binaryOverride: { override },
            home: home.url, children: nil, channel: .dev)
        guard case .found(let found, _) = await client.locateBinary() else {
            Issue.record("not found")
            return
        }
        #expect(found.source == .override)
    }

    @Test("the override is read through its closure at each locate, so a change applies to the next (GUI 7d)")
    func overrideReadAtEachLocate() async throws {
        let home = try BothChannelsHome()
        let override = Mutex<URL?>(nil)
        let client = ApogeeClient(
            identity: ClientIdentity(name: "Apogee", version: "test"), spawner: ProcessSpawner(),
            binaryOverride: { override.withLock { $0 } }, home: home.url, children: nil, channel: .dev)
        guard case .found(let first, _) = await client.locateBinary() else {
            Issue.record("not found")
            return
        }
        #expect(first.source != .override)
        #expect(first.url.lastPathComponent == "apogee-dev")
        override.withLock { $0 = home.url.appendingPathComponent(".local/bin/apogee") }
        guard case .found(let second, _) = await client.locateBinary() else {
            Issue.record("not found")
            return
        }
        #expect(second.source == .override)
        #expect(second.url.lastPathComponent == "apogee")
    }
}

/// The client's locate seam (GUI 7a): the app's connection answers where the
/// binary is -- this Mac's own search when This Mac is in use, a server's
/// answer, never this Mac's binary, when a server is.
@Suite("The client's connection (GUI 7a)", .timeLimit(.minutes(1)))
struct ClientConnectionTests {
    @Test("handed this Mac's search, a locate that uses it finds this Mac's binary")
    func localThroughTheSeam() async throws {
        let home = try BothChannelsHome()
        let client = ApogeeClient(
            identity: ClientIdentity(name: "Apogee", version: "test"), spawner: ProcessSpawner(), binaryOverride: { nil },
            home: home.url, children: nil, channel: .dev, locate: { local in await local() })
        guard case .found(let found, _) = await client.locateBinary() else {
            Issue.record("not found")
            return
        }
        #expect(found.url.lastPathComponent == "apogee-dev")
    }

    @Test("a server unreachable is the answer: this Mac's binary is never found in its place")
    func serverNeverFallsBack() async throws {
        let home = try BothChannelsHome()
        let client = ApogeeClient(
            identity: ClientIdentity(name: "Apogee", version: "test"), spawner: ProcessSpawner(), binaryOverride: { nil },
            home: home.url, children: nil, channel: .dev,
            locate: { _ in .unreachable(server: "studio.local", reason: "connection refused") })
        guard case .unreachable(let server, let reason) = await client.locateBinary() else {
            Issue.record("expected unreachable")
            return
        }
        #expect(server == "studio.local" && reason == "connection refused")
    }
}
