#if os(macOS)
import Foundation
import InfrastructureProcess

extension ReadRunner {
    /// Over real processes, on a Mac (GUI 7d: a platform file, by 8a's rule;
    /// elsewhere a runner is handed its spawner). Not a default argument:
    /// Swift compiles those into the caller, which would then have to link
    /// InfrastructureProcess.
    public init(timeout: Duration = .seconds(60)) {
        self.init(spawner: ProcessSpawner(), timeout: timeout)
    }
}
#endif
