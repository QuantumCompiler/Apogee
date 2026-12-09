// swift-tools-version: 6.2
//
// ApogeeKit: the Apogee client core as a Swift package (GUI 7d) -- the Mac
// app's Infrastructure, Data and Business modules, which the app links as its
// one copy and which other apps embed to drive Apogee over its machine mode.
//
// It sits at the repository root because SwiftPM finds a git-URL package's
// manifest only there; its targets build the folders under lib/src/darwin/
// that were the app's framework targets, keeping their `<Layer><Package>`
// names, so every `import` still says which layer it reaches. The layering
// check (lib/src/darwin/tests/architecture/layering) reads this manifest
// through `swift package dump-package` and holds it to the app's four-layer
// law: no dependencies, plugins, binary targets, unsafe flags or linker
// settings; Infrastructure, Data and Business only, never DataPreferences.
import PackageDescription

/// A module: its target name, its folder under lib/src/darwin/source/ and
/// tests/, what it depends on, and what its test target imports beside it.
struct Module {
    let name: String
    let folder: String
    let dependencies: [String]
    let testDependencies: [String]
    /// Whether its tests keep recorded documents in `Fixtures/`, read by
    /// `#filePath` and so left out of the target.
    var fixtures = false
}

let modules: [Module] = [
    Module(name: "InfrastructureProcess", folder: "infrastructure/process", dependencies: [], testDependencies: []),
    Module(name: "InfrastructureKeychain", folder: "infrastructure/keychain", dependencies: [], testDependencies: []),
    Module(
        name: "InfrastructureConnection", folder: "infrastructure/connection",
        dependencies: ["InfrastructureProcess"], testDependencies: []),
    Module(name: "DataProtocol", folder: "data/protocol", dependencies: [], testDependencies: [], fixtures: true),
    Module(name: "DataDiscovery", folder: "data/discovery", dependencies: ["InfrastructureProcess"], testDependencies: []),
    Module(name: "DataConnections", folder: "data/connections", dependencies: [], testDependencies: []),
    Module(
        name: "BusinessReads", folder: "business/reads", dependencies: ["InfrastructureProcess", "DataProtocol"],
        testDependencies: [], fixtures: true),
    Module(
        name: "BusinessJobs", folder: "business/jobs",
        dependencies: ["InfrastructureProcess", "DataProtocol", "BusinessReads"], testDependencies: [],
        fixtures: true),
    Module(
        name: "BusinessMedia", folder: "business/media", dependencies: ["DataProtocol", "BusinessReads"],
        testDependencies: [], fixtures: true),
    Module(
        name: "BusinessSession", folder: "business/session",
        dependencies: ["InfrastructureProcess", "DataProtocol", "DataDiscovery", "BusinessJobs"],
        testDependencies: []),
    Module(
        name: "BusinessConnections", folder: "business/connections",
        dependencies: [
            "InfrastructureProcess", "InfrastructureConnection", "InfrastructureKeychain", "DataConnections",
            "DataDiscovery",
        ],
        testDependencies: ["DataProtocol"]),
]

/// Every module's transitive dependencies, for its test target: a test
/// imports what its module's code hands it.
func closure(of module: Module) -> [String] {
    var seen: [String] = []
    func visit(_ name: String) {
        guard !seen.contains(name), let found = modules.first(where: { $0.name == name }) else { return }
        seen.append(name)
        found.dependencies.forEach(visit)
    }
    module.dependencies.forEach(visit)
    return seen
}

let package = Package(
    name: "ApogeeKit",
    platforms: [.macOS("27.0"), .iOS("27.0")],
    products:
        // One library per module, which the Mac app's frameworks link as they
        // linked its framework targets. Its linkage is left automatic: Xcode
        // builds a package target that several of the app's frameworks link
        // as one dynamic framework of its own and embeds it once, so a
        // process-wide value (`ChildRegistry.app`, `ShellPath.app`) exists
        // once in the app. (A `.dynamic` product of the module's own name
        // makes Xcode link each dependency into it statically, and refuses.)
        modules.map { .library(name: $0.name, targets: [$0.name]) }
        // The umbrella every embedder takes: every module, linked as the
        // embedder's build chooses. There is no umbrella module -- an
        // embedder imports the modules it uses, so its imports say the layer.
        + [.library(name: "ApogeeKit", targets: modules.map(\.name))],
    dependencies: [],
    targets: modules.flatMap { module -> [Target] in
        [
            .target(
                name: module.name, dependencies: module.dependencies.map { .target(name: $0) },
                path: "lib/src/darwin/source/\(module.folder)"),
            .testTarget(
                name: module.name + "Tests",
                dependencies: ([module.name] + closure(of: module) + module.testDependencies).map { .target(name: $0) },
                path: "lib/src/darwin/tests/\(module.folder)",
                exclude: module.fixtures ? ["Fixtures"] : []),
        ]
    },
    swiftLanguageModes: [.v6]
)
