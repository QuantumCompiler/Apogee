import Foundation
import Synchronization

/// The app's module map, as `Apogee.xcodeproj` declares it: every target, the
/// folder it builds, what it depends on and links, what it embeds -- read from
/// `project.pbxproj` itself, so the check reads exactly the graph Xcode
/// builds -- which test bundles the shared scheme runs, and what each other
/// shared scheme builds and tests (ADR 0004); and, since GUI 7d, the one
/// package the project references, ApogeeKit, as SwiftPM itself reads its
/// manifest (`swift package dump-package`), so both maps are held to one law.
struct ModuleMap {
    /// A shared scheme besides `Apogee`: what its Build action builds and its
    /// Test action runs, by target name.
    struct Scheme: Equatable {
        let built: [String]
        let tested: [String]
    }

    enum Kind: Equatable {
        case framework, application, test
        case other(String)
    }

    struct Dependency: Equatable {
        let name: String
        /// A product of a Swift package, rather than a target of this project.
        let isProduct: Bool
    }

    struct Target {
        let name: String
        let kind: Kind
        /// The folders the target builds (its file-system synchronized
        /// groups), relative to the project's directory. One, by the rules.
        let paths: [String]
        /// What it is built after or links: this project's targets, and any
        /// package product.
        let dependencies: [Dependency]
        /// This project's frameworks it links.
        let linked: [String]
        /// The package products it links (its Frameworks phase), by name:
        /// for the application, what Xcode embeds of the package.
        let linkedProducts: [String]
        /// This project's frameworks it embeds (an application's Frameworks/).
        let embedded: [String]
        /// Build settings it sets that reach outside the project
        /// (`OTHER_LDFLAGS`, `FRAMEWORK_SEARCH_PATHS` ...).
        let outsideSettings: [String]
        /// Whether a synchronized folder carves out membership exceptions.
        let hasMembershipExceptions: Bool
        /// The icon its asset catalog is compiled to name
        /// (`ASSETCATALOG_COMPILER_APPICON_NAME`), by build configuration.
        let appIconNames: [String: String]
        /// The build settings it sets to a single value, as written, by build
        /// configuration (GUI M18: the channel check reads the application's).
        let settings: [String: [String: String]]

        init(
            name: String, kind: Kind, paths: [String], dependencies: [Dependency] = [],
            linked: [String] = [], linkedProducts: [String] = [], embedded: [String] = [], outsideSettings: [String] = [],
            hasMembershipExceptions: Bool = false, appIconNames: [String: String] = [:],
            settings: [String: [String: String]] = [:]
        ) {
            self.linkedProducts = linkedProducts
            self.name = name
            self.kind = kind
            self.paths = paths
            self.dependencies = dependencies
            self.linked = linked
            self.embedded = embedded
            self.outsideSettings = outsideSettings
            self.hasMembershipExceptions = hasMembershipExceptions
            self.appIconNames = appIconNames
            self.settings = settings
        }

        /// The one folder it builds, when it builds exactly one.
        var path: String? { paths.count == 1 ? paths[0] : nil }
    }

    /// A Swift package the project references: a local one by its path from
    /// the project's folder, or a remote one by its URL.
    struct PackageReference: Equatable {
        let relativePath: String?
        let url: String?

        static func local(_ path: String) -> PackageReference { PackageReference(relativePath: path, url: nil) }
        static func remote(_ url: String) -> PackageReference { PackageReference(relativePath: nil, url: url) }
    }

    /// A package's manifest, as `swift package dump-package` prints it.
    struct Package: Equatable {
        struct Target: Equatable {
            let name: String
            /// `regular`, `test`, `executable`, `plugin`, `binary`, `system`, `macro`.
            let kind: String
            /// Relative to the package's root.
            let path: String?
            /// The targets and products it depends on, by name.
            let dependencies: [String]
            let exclude: [String]
            /// The settings it sets that reach outside the package:
            /// `unsafeFlags`, `linkerSettings`.
            let unsafe: [String]

            init(
                name: String, kind: String, path: String?, dependencies: [String] = [], exclude: [String] = [],
                unsafe: [String] = []
            ) {
                self.name = name
                self.kind = kind
                self.path = path
                self.dependencies = dependencies
                self.exclude = exclude
                self.unsafe = unsafe
            }
        }

        struct Product: Equatable {
            let name: String
            let targets: [String]
        }

        let name: String
        /// How many packages it depends on.
        let dependencies: Int
        let targets: [Target]
        let products: [Product]

        /// The manifest from `dump-package`'s JSON.
        init(json data: Data) throws {
            guard let object = try JSONSerialization.jsonObject(with: data) as? [String: Any],
                let name = object["name"] as? String
            else { throw MapError.malformed("the package's manifest dump is not a package") }
            self.name = name
            dependencies = (object["dependencies"] as? [Any])?.count ?? 0
            targets = ((object["targets"] as? [[String: Any]]) ?? []).map { target in
                let dependencies = ((target["dependencies"] as? [[String: Any]]) ?? []).compactMap { dependency in
                    dependency.values.compactMap { ($0 as? [Any])?.first as? String }.first
                }
                let unsafe = ((target["settings"] as? [[String: Any]]) ?? []).compactMap { setting -> String? in
                    if setting["tool"] as? String == "linker" { return "linkerSettings" }
                    if let kind = setting["kind"] as? [String: Any], kind["unsafeFlags"] != nil { return "unsafeFlags" }
                    return nil
                }
                return Target(
                    name: target["name"] as? String ?? "", kind: target["type"] as? String ?? "",
                    path: target["path"] as? String, dependencies: dependencies,
                    exclude: target["exclude"] as? [String] ?? [], unsafe: Array(Set(unsafe)).sorted())
            }
            products = ((object["products"] as? [[String: Any]]) ?? []).map {
                Product(name: $0["name"] as? String ?? "", targets: $0["targets"] as? [String] ?? [])
            }
        }

        init(name: String, dependencies: Int = 0, targets: [Target], products: [Product]) {
            self.name = name
            self.dependencies = dependencies
            self.targets = targets
            self.products = products
        }

        /// The manifest at `root`, read by SwiftPM itself: no text scrape.
        /// The package depends on nothing, so the dump touches no network.
        /// A toolchain that cannot be run fails, naming it -- never a skip.
        static func dump(at root: URL) throws -> Package {
            if let read = dumped.withLock({ $0[root.path] }) { return read }
            let package = try dumpOnce(at: root)
            dumped.withLock { $0[root.path] = package }
            return package
        }

        /// Each manifest read once a run: every check of the run reads the
        /// same file, and SwiftPM compiles a manifest to read it.
        private static let dumped = Mutex<[String: Package]>([:])

        private static func dumpOnce(at root: URL) throws -> Package {
            let scratch = FileManager.default.temporaryDirectory.appendingPathComponent("apogee-layering-\(UUID().uuidString)")
            defer { try? FileManager.default.removeItem(at: scratch) }
            let process = Process()
            process.executableURL = URL(fileURLWithPath: "/usr/bin/xcrun")
            process.arguments = ["swift", "package", "dump-package", "--package-path", root.path, "--scratch-path", scratch.path]
            let output = Pipe()
            let errors = Pipe()
            process.standardOutput = output
            process.standardError = errors
            do {
                try process.run()
            } catch {
                throw MapError.toolchain("xcrun swift package dump-package could not be run: \(error)")
            }
            let data = output.fileHandleForReading.readDataToEndOfFile()
            let said = String(decoding: errors.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
            process.waitUntilExit()
            guard process.terminationStatus == 0 else {
                throw MapError.toolchain(
                    "xcrun swift package dump-package exited \(process.terminationStatus): \(said.trimmingCharacters(in: .whitespacesAndNewlines))")
            }
            return try Package(json: data)
        }
    }

    let targets: [Target]
    /// Swift packages the project references.
    let packageReferences: [PackageReference]
    /// The manifest of the local package the project references, read where
    /// it sits; `nil` when it references none.
    let package: Package?
    /// Build settings the project itself sets that reach outside it.
    let projectOutsideSettings: [String]
    /// The test bundles the shared scheme `Apogee` runs; `nil` without the scheme.
    let schemeTestables: [String]?
    /// The other shared schemes, by their names.
    let schemes: [String: Scheme]

    init(
        targets: [Target], packageReferences: [PackageReference] = [], package: Package? = nil,
        projectOutsideSettings: [String] = [], schemeTestables: [String]?, schemes: [String: Scheme] = [:]
    ) {
        self.targets = targets
        self.packageReferences = packageReferences
        self.package = package
        self.projectOutsideSettings = projectOutsideSettings
        self.schemeTestables = schemeTestables
        self.schemes = schemes
    }

    /// Settings that would let a target find or link something this project
    /// does not build.
    static let outsideSettingNames = [
        "OTHER_LDFLAGS", "OTHER_SWIFT_FLAGS", "LIBRARY_SEARCH_PATHS", "FRAMEWORK_SEARCH_PATHS",
        "SYSTEM_FRAMEWORK_SEARCH_PATHS", "HEADER_SEARCH_PATHS", "SWIFT_INCLUDE_PATHS",
    ]

    enum MapError: Error, CustomStringConvertible {
        case malformed(String)
        case toolchain(String)
        var description: String {
            switch self {
            case .malformed(let what): "project.pbxproj not understood: \(what)"
            case .toolchain(let what): "the package's manifest could not be read: \(what)"
            }
        }
    }

    /// The project at `project` (an `.xcodeproj` directory), and the local
    /// package it references, its manifest read where it sits.
    init(projectAt project: URL) throws {
        let data = try Data(contentsOf: project.appendingPathComponent("project.pbxproj"))
        guard let plist = try PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any]
        else { throw MapError.malformed("not a property list") }
        let scheme = try? String(
            contentsOf: project.appendingPathComponent("xcshareddata/xcschemes/Apogee.xcscheme"), encoding: .utf8)
        let map = try ModuleMap(projectPlist: plist, schemeXML: scheme, schemes: Self.sharedSchemes(of: project))
        let local = map.packageReferences.compactMap(\.relativePath).first
        let package = try local.map {
            try Package.dump(at: project.deletingLastPathComponent().appendingPathComponent($0).standardizedFileURL)
        }
        self.init(
            targets: map.targets, packageReferences: map.packageReferences, package: package,
            projectOutsideSettings: map.projectOutsideSettings, schemeTestables: map.schemeTestables,
            schemes: map.schemes)
    }

    /// The project's shared schemes besides `Apogee`, read from
    /// `xcshareddata/xcschemes/`.
    static func sharedSchemes(of project: URL) -> [String: Scheme] {
        let folder = project.appendingPathComponent("xcshareddata/xcschemes")
        let files = (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)) ?? []
        var schemes: [String: Scheme] = [:]
        for file in files where file.pathExtension == "xcscheme" && file.deletingPathExtension().lastPathComponent != "Apogee" {
            guard let xml = try? String(contentsOf: file, encoding: .utf8) else { continue }
            schemes[file.deletingPathExtension().lastPathComponent] = scheme(xml)
        }
        return schemes
    }

    /// What a scheme's Build action builds and its Test action runs.
    static func scheme(_ xml: String) -> Scheme {
        Scheme(built: blueprints(in: xml, between: "<BuildActionEntries>", and: "</BuildActionEntries>"), tested: testables(inScheme: xml))
    }

    /// The `BlueprintName`s of the `BuildableReference`s between two tags.
    static func blueprints(in xml: String, between open: String, and close: String) -> [String] {
        guard let start = xml.range(of: open), let end = xml.range(of: close) else { return [] }
        return xml[start.upperBound..<end.lowerBound].components(separatedBy: "BlueprintName = \"").dropFirst().compactMap {
            $0.split(separator: "\"", maxSplits: 1).first.map(String.init)
        }
    }

    /// The project from its parsed property list, the shared scheme's XML,
    /// and the other shared schemes.
    init(projectPlist plist: [String: Any], schemeXML: String?, schemes: [String: Scheme] = [:]) throws {
        guard let objects = plist["objects"] as? [String: [String: Any]],
            let rootID = plist["rootObject"] as? String, let root = objects[rootID]
        else { throw MapError.malformed("no objects or root object") }

        func object(_ id: Any?) -> [String: Any]? { (id as? String).flatMap { objects[$0] } }
        func ids(_ value: Any?) -> [String] { (value as? [String]) ?? [] }

        // Each group's parent, to spell a folder's whole path from the main group down.
        var parent: [String: String] = [:]
        for (id, entry) in objects where entry["isa"] as? String == "PBXGroup" {
            for child in ids(entry["children"]) { parent[child] = id }
        }
        func fullPath(of id: String) -> String {
            var parts: [String] = []
            var current: String? = id
            while let id = current, let entry = objects[id] {
                if let path = entry["path"] as? String { parts.insert(path, at: 0) }
                current = parent[id]
            }
            return parts.joined(separator: "/")
        }

        func outside(_ configurationList: Any?) -> [String] {
            let configurations = ids(object(configurationList)?["buildConfigurations"]).compactMap { objects[$0] }
            let keys = Set(configurations.flatMap { (($0["buildSettings"] as? [String: Any]) ?? [:]).keys })
            return Self.outsideSettingNames.filter { keys.contains($0) }
        }

        func settings(_ configurationList: Any?) -> [String: [String: String]] {
            var byConfiguration: [String: [String: String]] = [:]
            for configuration in ids(object(configurationList)?["buildConfigurations"]).compactMap({ objects[$0] }) {
                guard let name = configuration["name"] as? String else { continue }
                let settings = configuration["buildSettings"] as? [String: Any] ?? [:]
                byConfiguration[name] = settings.compactMapValues { $0 as? String }
            }
            return byConfiguration
        }

        func appIconNames(_ configurationList: Any?) -> [String: String] {
            settings(configurationList).compactMapValues { $0["ASSETCATALOG_COMPILER_APPICON_NAME"] }
        }

        // Which target makes which product file.
        var productOwner: [String: String] = [:]
        let nativeTargets = ids(root["targets"]).compactMap { id in objects[id].map { (id, $0) } }
        for (_, target) in nativeTargets {
            if let product = target["productReference"] as? String, let name = target["name"] as? String {
                productOwner[product] = name
            }
        }

        var targets: [Target] = []
        for (_, target) in nativeTargets {
            guard let name = target["name"] as? String else { throw MapError.malformed("a target without a name") }
            let kind: Kind =
                switch target["productType"] as? String {
                case "com.apple.product-type.framework": .framework
                case "com.apple.product-type.application": .application
                case "com.apple.product-type.bundle.unit-test": .test
                case let other: .other(other ?? "unknown")
                }
            let groups = ids(target["fileSystemSynchronizedGroups"])
            let exceptions = groups.contains { !ids(objects[$0]?["exceptions"]).isEmpty }

            var dependencies: [Dependency] = []
            func depend(_ dependency: Dependency) {
                if !dependencies.contains(dependency) { dependencies.append(dependency) }
            }
            for id in ids(target["dependencies"]) {
                let entry = objects[id]
                if let other = object(entry?["target"])?["name"] as? String {
                    depend(Dependency(name: other, isProduct: false))
                } else if let product = object(entry?["productRef"])?["productName"] as? String {
                    depend(Dependency(name: product, isProduct: true))
                } else if let remote = object(entry?["targetProxy"])?["remoteInfo"] as? String {
                    depend(Dependency(name: remote, isProduct: false))
                }
            }
            for id in ids(target["packageProductDependencies"]) {
                depend(Dependency(name: (objects[id]?["productName"] as? String) ?? id, isProduct: true))
            }

            var linked: [String] = []
            var linkedProducts: [String] = []
            var embedded: [String] = []
            for phase in ids(target["buildPhases"]).compactMap({ objects[$0] }) {
                let isa = phase["isa"] as? String
                let embeds = isa == "PBXCopyFilesBuildPhase" && (phase["dstSubfolderSpec"] as? String) == "10"
                guard isa == "PBXFrameworksBuildPhase" || embeds else { continue }
                for file in ids(phase["files"]).compactMap({ objects[$0] }) {
                    if let product = object(file["productRef"])?["productName"] as? String {
                        depend(Dependency(name: product, isProduct: true))
                        if !embeds && !linkedProducts.contains(product) { linkedProducts.append(product) }
                    } else if let reference = file["fileRef"] as? String, let owner = productOwner[reference] {
                        if embeds { embedded.append(owner) } else { linked.append(owner) }
                    }
                }
            }
            for name in linked { depend(Dependency(name: name, isProduct: false)) }

            targets.append(
                Target(
                    name: name, kind: kind, paths: groups.map(fullPath(of:)), dependencies: dependencies,
                    linked: linked, linkedProducts: linkedProducts, embedded: embedded, outsideSettings: outside(target["buildConfigurationList"]),
                    hasMembershipExceptions: exceptions,
                    appIconNames: appIconNames(target["buildConfigurationList"]),
                    settings: settings(target["buildConfigurationList"])))
        }

        let references = ids(root["packageReferences"]).compactMap { objects[$0] }.map { reference in
            PackageReference(relativePath: reference["relativePath"] as? String, url: reference["repositoryURL"] as? String)
        }
        self.init(
            targets: targets, packageReferences: references,
            projectOutsideSettings: outside(root["buildConfigurationList"]),
            schemeTestables: schemeXML.map(Self.testables(inScheme:)), schemes: schemes)
    }

    /// The `BlueprintName`s of a scheme's `<Testables>`, skipped ones left out.
    static func testables(inScheme xml: String) -> [String] {
        guard let start = xml.range(of: "<Testables>"), let end = xml.range(of: "</Testables>") else { return [] }
        let block = String(xml[start.upperBound..<end.lowerBound])
        return block.components(separatedBy: "<TestableReference").dropFirst().compactMap { reference in
            guard !reference.contains("skipped = \"YES\""),
                let open = reference.range(of: "BlueprintName = \""),
                let close = reference[open.upperBound...].firstIndex(of: "\"")
            else { return nil }
            return String(reference[open.upperBound..<close])
        }
    }
}
