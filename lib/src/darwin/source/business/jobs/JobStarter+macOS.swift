#if os(macOS)
import Foundation
import InfrastructureProcess

extension JobStarter {
    /// Over real processes on a Mac, listed in the app's registry (GUI 7d: a
    /// platform file, by 8a's rule; elsewhere a starter is handed its
    /// spawner).
    public init() {
        self.init(spawner: ProcessSpawner(), folder: nil, registry: .app)
    }

    /// Over real processes on a Mac, listed in `registry`.
    public init(registry: ChildRegistry) {
        self.init(spawner: ProcessSpawner(), folder: nil, registry: registry)
    }
}
#endif
