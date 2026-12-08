#if os(macOS)
import BusinessJobs
import DataDiscovery
import Foundation
import InfrastructureProcess

extension ApogeeClient {
    /// A client on a Mac: real processes, the person's home directory, each
    /// session listed in the app's registry, no binary override (GUI 7d: a
    /// platform file, by 8a's rule).
    ///
    /// Spelled out here rather than as default arguments: Swift compiles a
    /// public initializer's default arguments into its caller, so defaults
    /// naming `ProcessSpawner` would make every caller link
    /// InfrastructureProcess -- which `PresentationApp` once did not, and its
    /// link failed for it (2026-10-20).
    public init(identity: ClientIdentity) {
        self.init(identity: identity, children: .app)
    }

    /// A client on a Mac, its sessions listed in `children`.
    public init(identity: ClientIdentity, children: ChildRegistry) {
        self.init(identity: identity, children: children, channel: .release)
    }

    /// A client on a Mac on `channel`, its sessions listed in `children`;
    /// discovery alone finds its binary.
    public init(identity: ClientIdentity, children: ChildRegistry, channel: InstallChannel) {
        self.init(
            identity: identity, spawner: ProcessSpawner(), binaryOverride: { nil },
            home: FileManager.default.homeDirectoryForCurrentUser, children: children, channel: channel)
    }
}
#endif
