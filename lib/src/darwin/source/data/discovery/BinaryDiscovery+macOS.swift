#if os(macOS)
import Foundation
import InfrastructureProcess

extension BinaryDiscovery {
    /// Discovery in the person's own home directory on a Mac (GUI 7d: a
    /// platform file, by 8a's rule; elsewhere discovery is handed its home).
    public init(spawner: any ChildSpawner, timeout: Duration = .seconds(10)) {
        self.init(spawner: spawner, home: FileManager.default.homeDirectoryForCurrentUser, timeout: timeout)
    }
}
#endif
