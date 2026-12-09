import Foundation
import Testing

/// The app's directory, lib/src/darwin: this file is
/// tests/architecture/layering/LayeringTests.swift.
private let appRoot = URL(fileURLWithPath: #filePath)
    .deletingLastPathComponent().deletingLastPathComponent()
    .deletingLastPathComponent().deletingLastPathComponent()

private let project = appRoot.appendingPathComponent("Apogee.xcodeproj")

@Suite("The layering check, on this project")
struct LayeringOnThisProjectTests {
    @Test("Apogee.xcodeproj and the sources hold ADR 0001, ADR 0002 and ADR 0004")
    func thisProjectHoldsTheLaw() throws {
        let map = try ModuleMap(projectAt: project)
        let violations = LayeringCheck(map: map, tree: DiskTree(root: appRoot)).violations()
        #expect(violations.isEmpty, "\(violations.joined(separator: "\n"))")
    }

    @Test("every layer has a module, in the project or ApogeeKit, so the shape is real rather than aspirational")
    func everyLayerIsPresent() throws {
        let map = try ModuleMap(projectAt: project)
        let paths =
            map.targets.filter { $0.kind == .framework }.compactMap(\.path)
            + (map.package?.targets ?? []).filter { $0.kind == "regular" }.compactMap {
                $0.path.map { String($0.dropFirst(LayeringCheck.appFolder.count)) }
            }
        let layers = Set(paths.compactMap { $0.split(separator: "/").dropFirst().first.map(String.init) })
        for layer in LayeringCheck.layers {
            #expect(layers.contains(layer), "no module in \(layer)")
        }
    }

    @Test("a dependency planted in the real project file fails as an upward edge")
    func plantedProjectFails() throws {
        let data = try Data(contentsOf: project.appendingPathComponent("project.pbxproj"))
        var plist = try #require(
            try PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any])
        var objects = try #require(plist["objects"] as? [String: [String: Any]])
        func targetID(_ name: String) throws -> String {
            try #require(objects.first { $0.value["isa"] as? String == "PBXNativeTarget" && $0.value["name"] as? String == name }?.key)
        }
        // DataPreferences made to depend on PresentationStyles, as Xcode would write it.
        let preferences = try targetID("DataPreferences")
        objects["PLANTED0000000000000DEP1"] = [
            "isa": "PBXTargetDependency", "target": try targetID("PresentationStyles"),
        ]
        let dependencies = (objects[preferences]?["dependencies"] as? [String]) ?? []
        objects[preferences]?["dependencies"] = dependencies + ["PLANTED0000000000000DEP1"]
        plist["objects"] = objects
        let scheme = try String(
            contentsOf: project.appendingPathComponent("xcshareddata/xcschemes/Apogee.xcscheme"), encoding: .utf8)
        let planted = try ModuleMap(projectPlist: plist, schemeXML: scheme, schemes: ModuleMap.sharedSchemes(of: project))
        let real = try ModuleMap(projectAt: project)
        let map = ModuleMap(
            targets: planted.targets, packageReferences: planted.packageReferences, package: real.package,
            schemeTestables: planted.schemeTestables, schemes: planted.schemes)
        let violations = LayeringCheck(map: map, tree: DiskTree(root: appRoot)).violations()
        #expect(violations == [
            "upward edge: DataPreferences (data) depends on PresentationStyles (presentation) -- dependencies point down"
        ])
    }

    @Test("ApogeeKit's manifest is read by SwiftPM, and a dependency planted in it fails as an upward edge (GUI 7d)")
    func plantedManifestFails() throws {
        let real = try ModuleMap(projectAt: project)
        let package = try #require(real.package, "the project references ApogeeKit and its manifest is read")
        #expect(real.packageReferences == [.local("../../..")])
        #expect(package.name == "ApogeeKit")
        #expect(package.targets.contains { $0.name == "BusinessSession" && $0.path == "lib/src/darwin/source/business/session" })
        let targets = package.targets.map { target in
            target.name == "DataProtocol"
                ? ModuleMap.Package.Target(
                    name: target.name, kind: target.kind, path: target.path, dependencies: ["BusinessSession"])
                : target
        }
        let map = ModuleMap(
            targets: real.targets, packageReferences: real.packageReferences,
            package: ModuleMap.Package(name: package.name, targets: targets, products: package.products),
            schemeTestables: real.schemeTestables, schemes: real.schemes)
        #expect(LayeringCheck(map: map, tree: DiskTree(root: appRoot)).violations() == [
            "upward edge: DataProtocol (data) depends on BusinessSession (business) -- dependencies point down"
        ])
    }

    @Test("the manifest dump is read as SwiftPM prints it: dependencies, excludes and unsafe settings")
    func manifestDumpRead() throws {
        let json = #"""
            {"name":"ApogeeKit","dependencies":[{"sourceControl":[{}]}],
             "products":[{"name":"DataProtocol","targets":["DataProtocol"],"type":{"library":["automatic"]}}],
             "targets":[
              {"name":"DataProtocol","type":"regular","path":"lib/src/darwin/source/data/protocol","exclude":[],
               "dependencies":[{"target":["InfrastructureProcess",null]},{"byName":["DataDiscovery",null]},{"product":["Other","pkg",null,null]}],
               "settings":[{"tool":"swift","kind":{"unsafeFlags":[["-Xfrontend"]]}},{"tool":"linker","kind":{"linkedLibrary":["z"]}}]},
              {"name":"DataProtocolTests","type":"test","path":"lib/src/darwin/tests/data/protocol","exclude":["Fixtures"],"dependencies":[],"settings":[]}
             ]}
            """#
        let package = try ModuleMap.Package(json: Data(json.utf8))
        #expect(package.dependencies == 1)
        #expect(package.products == [.init(name: "DataProtocol", targets: ["DataProtocol"])])
        #expect(package.targets[0].dependencies == ["InfrastructureProcess", "DataDiscovery", "Other"])
        #expect(package.targets[0].unsafe == ["linkerSettings", "unsafeFlags"])
        #expect(package.targets[1].exclude == ["Fixtures"])
    }

    @Test("every Presentation module's own scheme is on disk, read for what it builds and tests")
    func moduleSchemesOnDisk() throws {
        let map = try ModuleMap(projectAt: project)
        let presentation = map.targets.filter { $0.kind == .framework && $0.name.hasPrefix("Presentation") }.map(\.name)
        #expect(presentation.count >= 19)
        for name in presentation {
            #expect(map.schemes[name] == ModuleMap.Scheme(built: [name], tested: [name + "Tests"]), "\(name)")
        }
    }

    @Test("the scheme's testables are read by name, a skipped one left out")
    func schemeTestables() {
        let xml = """
            <TestAction>
               <Testables>
                  <TestableReference
                     skipped = "NO">
                     <BuildableReference
                        BlueprintName = "DataProtocolTests">
                     </BuildableReference>
                  </TestableReference>
                  <TestableReference
                     skipped = "YES">
                     <BuildableReference
                        BlueprintName = "BusinessSessionTests">
                     </BuildableReference>
                  </TestableReference>
               </Testables>
            </TestAction>
            """
        #expect(ModuleMap.testables(inScheme: xml) == ["DataProtocolTests"])
    }
}

/// A clean project in miniature -- the four layers, the app, styles, the entry
/// point and their tests -- that each test plants one violation into.
private struct Planted {
    var targets: [ModuleMap.Target] = [
        framework("InfrastructureProcess", "source/infrastructure/process"),
        framework("DataProtocol", "source/data/protocol"),
        framework("BusinessSession", "source/business/session", ["InfrastructureProcess", "DataProtocol"]),
        framework("PresentationStyles", "source/presentation/styles"),
        framework("PresentationApp", "source/presentation/app", ["PresentationStyles", "BusinessSession"]),
        ModuleMap.Target(
            name: "Apogee", kind: .application, paths: ["source/main"],
            dependencies: [ModuleMap.Dependency(name: "PresentationApp", isProduct: false)],
            linked: ["PresentationApp"],
            embedded: ["PresentationApp", "PresentationStyles", "BusinessSession", "InfrastructureProcess", "DataProtocol"]),
        test("InfrastructureProcessTests", "tests/infrastructure/process"),
        test("DataProtocolTests", "tests/data/protocol"),
        test("BusinessSessionTests", "tests/business/session"),
        test("PresentationStylesTests", "tests/presentation/styles"),
        test("PresentationAppTests", "tests/presentation/app"),
        test("ArchitectureLayeringTests", "tests/architecture/layering"),
    ]
    var packageReferences: [ModuleMap.PackageReference] = []
    var package: ModuleMap.Package?
    var schemes: [String: ModuleMap.Scheme] = [
        "PresentationStyles": .init(built: ["PresentationStyles"], tested: ["PresentationStylesTests"]),
        "PresentationApp": .init(built: ["PresentationApp"], tested: ["PresentationAppTests"]),
    ]
    var schemeTestables: [String]? = [
        "InfrastructureProcessTests", "DataProtocolTests", "BusinessSessionTests", "PresentationStylesTests",
        "PresentationAppTests", "ArchitectureLayeringTests",
    ]
    var files: [String: String] = [
        "source/infrastructure/process/ChildCommand.swift": "import Foundation\n",
        "source/data/protocol/MachineProtocol.swift": "public enum MachineProtocol {}\n",
        "source/business/session/ChatLaunch.swift": "import DataProtocol\nimport InfrastructureProcess\n",
        "source/presentation/styles/Palette.swift": "import AppKit\nimport SwiftUI\n",
        "source/presentation/app/Views/ApogeeApp.swift": "import PresentationStyles\nimport SwiftUI\n",
        "source/presentation/app/ViewModels/AppViewModel.swift": "import BusinessSession\nimport Observation\n",
        "source/main/ApogeeMain.swift": "import PresentationApp\n",
        "source/infrastructure/CLAUDE.md": "# Infrastructure\n\n**Modules:** `process` -- the child.\n",
        "source/data/CLAUDE.md": "# Data\n\n**Modules:** `protocol`.\n",
        "source/business/CLAUDE.md": "# Business\n\n**Modules:** `session`.\n",
        "source/presentation/CLAUDE.md": "# Presentation\n\n**Modules:** `styles`, `app`.\n",
        "tests/presentation/shell/Fixtures/command-words.txt": "config\nembed\nmodels\nvideo\n",
    ]

    /// A framework that links -- and so depends on -- `links`.
    static func framework(_ name: String, _ path: String, _ links: [String] = []) -> ModuleMap.Target {
        ModuleMap.Target(
            name: name, kind: .framework, paths: [path],
            dependencies: links.map { ModuleMap.Dependency(name: $0, isProduct: false) }, linked: links)
    }

    static func test(_ name: String, _ path: String) -> ModuleMap.Target {
        ModuleMap.Target(name: name, kind: .test, paths: [path])
    }

    func index(_ name: String) -> Int { targets.firstIndex { $0.name == name }! }

    /// `name` with its fields changed by `change`.
    mutating func change(_ name: String, _ change: (inout Fields) -> Void) {
        let target = targets[index(name)]
        var fields = Fields(target)
        change(&fields)
        targets[index(name)] = fields.target(name: name, kind: target.kind)
    }

    struct Fields {
        var paths: [String]
        var dependencies: [ModuleMap.Dependency]
        var linked: [String]
        var linkedProducts: [String]
        var embedded: [String]
        var outsideSettings: [String]
        var hasMembershipExceptions: Bool

        init(_ target: ModuleMap.Target) {
            paths = target.paths
            dependencies = target.dependencies
            linked = target.linked
            linkedProducts = target.linkedProducts
            embedded = target.embedded
            outsideSettings = target.outsideSettings
            hasMembershipExceptions = target.hasMembershipExceptions
        }

        func target(name: String, kind: ModuleMap.Kind) -> ModuleMap.Target {
            ModuleMap.Target(
                name: name, kind: kind, paths: paths, dependencies: dependencies, linked: linked,
                linkedProducts: linkedProducts, embedded: embedded, outsideSettings: outsideSettings, hasMembershipExceptions: hasMembershipExceptions)
        }
    }

    func violations() -> [String] {
        LayeringCheck(
            map: ModuleMap(
                targets: targets, packageReferences: packageReferences, package: package, schemeTestables: schemeTestables,
                schemes: schemes),
            tree: PlantedTree(files: files)
        ).violations()
    }
}

@Suite("The layering check, on planted violations")
struct LayeringPlantedTests {
    @Test("the miniature is clean before anything is planted")
    func baselineIsClean() {
        #expect(Planted().violations() == [])
    }

    /// The miniature with the server window's business module (GUI 10b) and
    /// the connection module beside it, both clean.
    private func withServerWindow() -> Planted {
        var planted = Planted()
        planted.targets.append(Planted.framework("InfrastructureConnection", "source/infrastructure/connection"))
        planted.targets.append(Planted.framework("BusinessServer", "source/business/server", ["InfrastructureProcess"]))
        planted.targets.append(Planted.test("InfrastructureConnectionTests", "tests/infrastructure/connection"))
        planted.targets.append(Planted.test("BusinessServerTests", "tests/business/server"))
        planted.schemeTestables? += ["InfrastructureConnectionTests", "BusinessServerTests"]
        planted.files["source/infrastructure/connection/RoutingSpawner.swift"] = "import Foundation\nlet session = URLSession.shared\n"
        planted.files["source/business/server/ServerVerbs.swift"] = "import Foundation\nimport InfrastructureProcess\n"
        planted.files["source/infrastructure/CLAUDE.md"] = "# Infrastructure\n\n**Modules:** `process` -- the child, `connection`.\n"
        planted.files["source/business/CLAUDE.md"] = "# Business\n\n**Modules:** `session`, `server`.\n"
        return planted
    }

    @Test("10b: the server window's modules reach this Mac's binary over pipes alone -- a server-reaching dependency, its import, or a socket fails")
    func serverWindowPipesOnly() {
        #expect(withServerWindow().violations() == [], "a URLSession in another module is not the window's")

        var depends = withServerWindow()
        depends.change("BusinessServer") { $0.dependencies.append(.init(name: "InfrastructureConnection", isProduct: false)) }
        depends.files["source/business/server/ServerVerbs.swift"] = "import Foundation\nimport InfrastructureConnection\n"
        #expect(depends.violations() == [
            "BusinessServer depends on InfrastructureConnection: the server window drives this Mac's binary over pipes, never a server's connection",
            "source/business/server/ServerVerbs.swift:2: imports InfrastructureConnection -- the server window drives this Mac's binary over pipes, never a server's connection",
        ])

        var socket = withServerWindow()
        socket.files["source/business/server/ServerVerbs.swift"] = "import Foundation\nimport Network\nlet s = URLSession.shared\n"
        #expect(socket.violations() == [
            "source/business/server/ServerVerbs.swift:2: names importNetwork -- the server window never opens a socket, even to its own Mac's port",
            "source/business/server/ServerVerbs.swift:3: names URLSession -- the server window never opens a socket, even to its own Mac's port",
        ])
    }

    @Test("an empty map is refused, never passed")
    func emptyMapRefused() {
        var planted = Planted()
        planted.targets = []
        #expect(planted.violations() == [
            "the module map is empty: Apogee.xcodeproj declares no targets, and an empty map proves nothing"
        ])
    }

    @Test("an upward edge fails, naming both targets and their layers")
    func upwardEdge() {
        var planted = Planted()
        planted.change("DataProtocol") { $0.dependencies.append(.init(name: "BusinessSession", isProduct: false)) }
        #expect(planted.violations() == [
            "upward edge: DataProtocol (data) depends on BusinessSession (business) -- dependencies point down"
        ])
    }

    @Test("a SwiftUI import in a ViewModels/ file fails")
    func swiftUIInViewModel() {
        var planted = Planted()
        planted.files["source/presentation/app/ViewModels/AppViewModel.swift"] = "import Foundation\nimport SwiftUI\n"
        #expect(planted.violations() == [
            "source/presentation/app/ViewModels/AppViewModel.swift imports SwiftUI: a view-model stays free of UI frameworks, so it tests headlessly"
        ])
    }

    @Test("styles leaning on a sibling Presentation module fails")
    func stylesOnSibling() {
        var planted = Planted()
        planted.change("PresentationStyles") { $0.dependencies.append(.init(name: "PresentationApp", isProduct: false)) }
        #expect(planted.violations() == [
            "PresentationStyles depends on its sibling PresentationApp: styles is the Presentation layer's floor and leans on no other module"
        ])
    }

    @Test("a UI framework below Presentation fails")
    func uiFrameworkInBusiness() {
        var planted = Planted()
        planted.files["source/business/session/ChatLaunch.swift"] = "@preconcurrency import AppKit\n"
        #expect(planted.violations() == [
            "source/business/session/ChatLaunch.swift imports AppKit: UI frameworks stay in Presentation, and BusinessSession is business"
        ])
    }

    @Test("an import of an undeclared module of the project fails")
    func undeclaredImport() {
        var planted = Planted()
        planted.files["source/data/protocol/MachineProtocol.swift"] = "import InfrastructureProcess\n"
        #expect(planted.violations() == [
            "source/data/protocol/MachineProtocol.swift imports InfrastructureProcess, which DataProtocol does not declare as a dependency"
        ])
    }

    @Test("anything from outside the project fails: a package, a product, a search path, a linker flag")
    func outsideTheProject() {
        var planted = Planted()
        planted.packageReferences = [.remote("https://example.com/cli.git")]
        planted.change("BusinessSession") { $0.dependencies.append(.init(name: "ApogeeCLI", isProduct: true)) }
        planted.change("InfrastructureProcess") { $0.outsideSettings = ["LIBRARY_SEARCH_PATHS", "OTHER_LDFLAGS"] }
        #expect(planted.violations() == [
            "Apogee.xcodeproj references the remote package https://example.com/cli.git: the one package it references is ApogeeKit, by its local path ../../..",
            "InfrastructureProcess sets LIBRARY_SEARCH_PATHS: the app links nothing it does not build",
            "InfrastructureProcess sets OTHER_LDFLAGS: the app links nothing it does not build",
            "BusinessSession depends on the package product ApogeeCLI, which is not a module of ApogeeKit: the app links nothing else outside this project",
        ])
    }

    @Test("a module outside source/<layer>/<package>/, misnamed, or not one folder whole, fails")
    func placementAndNaming() {
        var planted = Planted()
        planted.targets[planted.index("DataProtocol")] = Planted.framework("Protocol", "source/data/protocol")
        planted.targets.append(Planted.framework("Helpers", "source/util/helpers"))
        planted.change("InfrastructureProcess") { $0.hasMembershipExceptions = true }
        #expect(planted.violations() == [
            "InfrastructureProcess excludes files from its folder: the directory is the module, whole",
            "Protocol is at source/data/protocol, so it must be named DataProtocol",
            "Helpers is at source/util/helpers, not source/<layer>/<package>/ with a layer of infrastructure, data, business, presentation",
            "BusinessSession depends on DataProtocol, which is not a module of this map",
            "Apogee embeds DataProtocol, which nothing it links needs",
            "DataProtocolTests is at tests/data/protocol, so it must be named ProtocolTests",
        ])
    }

    @Test("a Presentation module without the MVVM shape fails")
    func mvvmShape() {
        var planted = Planted()
        planted.files.removeValue(forKey: "source/presentation/app/ViewModels/AppViewModel.swift")
        planted.files["source/presentation/app/Loose.swift"] = "import SwiftUI\n"
        #expect(planted.violations() == [
            "PresentationApp has no ViewModels/ with a Swift file in it: a Presentation module is Views/ + ViewModels/",
            "source/presentation/app/Loose.swift sits at the root of PresentationApp: its files live in Views/, ViewModels/ or a directory of their own",
        ])
    }

    @Test("an application missing a framework it needs at run time fails, and so does one embedding a stray")
    func applicationEmbeds() {
        var planted = Planted()
        planted.change("Apogee") {
            $0.embedded.removeAll { $0 == "InfrastructureProcess" }
        }
        planted.targets.append(Planted.framework("PresentationExtra", "source/presentation/extra"))
        planted.files["source/presentation/extra/Views/Extra.swift"] = "import SwiftUI\n"
        planted.files["source/presentation/extra/ViewModels/ExtraModel.swift"] = "import Foundation\n"
        planted.files["source/presentation/CLAUDE.md"] = "**Modules:** `styles`, `app`, `extra`.\n"
        planted.targets.append(Planted.test("PresentationExtraTests", "tests/presentation/extra"))
        planted.schemeTestables?.append("PresentationExtraTests")
        planted.schemes["PresentationExtra"] = .init(built: ["PresentationExtra"], tested: ["PresentationExtraTests"])
        planted.change("Apogee") { $0.embedded.append("PresentationExtra") }
        #expect(planted.violations() == [
            "Apogee does not embed InfrastructureProcess, which it needs at run time: the app would not launch",
            "Apogee embeds PresentationExtra, which nothing it links needs",
        ])
    }

    @Test("the entry point is one file at source/main/, importing only what the application declares")
    func entryPoint() {
        var planted = Planted()
        planted.files["source/main/Helpers.swift"] = "import BusinessSession\n"
        #expect(planted.violations() == [
            "source/main/ holds 2 Swift files: the entry point is one file, and the app itself is PresentationApp",
            "source/main/Helpers.swift imports BusinessSession, which Apogee does not declare as a dependency",
        ])
    }

    @Test("a module without its mirroring test bundle fails, and so does a misnamed one")
    func testsMirror() {
        var planted = Planted()
        planted.targets.removeAll { $0.name == "DataProtocolTests" }
        planted.schemeTestables?.removeAll { $0 == "DataProtocolTests" }
        planted.targets.append(Planted.test("SessionTests", "tests/business/session"))
        planted.targets.append(Planted.test("ArchitectureStrayTests", "tests/architecture/other/deeper"))
        planted.schemeTestables? += ["SessionTests", "ArchitectureStrayTests"]
        #expect(planted.violations() == [
            "SessionTests is at tests/business/session, so it must be named BusinessSessionTests",
            "ArchitectureStrayTests is at tests/architecture/other/deeper: an architecture check sits directly under tests/architecture/",
            "DataProtocol has no test bundle at tests/data/protocol/",
        ])
    }

    @Test("a test bundle the shared scheme does not run fails, and so does a missing scheme")
    func schemeRunsEveryBundle() {
        var planted = Planted()
        planted.schemeTestables?.removeAll { $0 == "BusinessSessionTests" }
        #expect(planted.violations() == [
            "BusinessSessionTests is not a testable of the shared scheme Apogee: its tests would never run"
        ])
        planted.schemeTestables = nil
        #expect(planted.violations() == [
            "the shared scheme Apogee (xcshareddata/xcschemes/Apogee.xcscheme) is missing: it is what runs the tests"
        ])
    }

    @Test("a Presentation module without its own scheme fails, and so does a scheme that builds or tests the wrong target")
    func moduleSchemes() {
        var planted = Planted()
        planted.schemes.removeValue(forKey: "PresentationStyles")
        planted.schemes["PresentationApp"] = .init(built: ["Apogee"], tested: ["PresentationAppTests", "BusinessSessionTests"])
        #expect(planted.violations() == [
            "PresentationStyles has no shared scheme (xcshareddata/xcschemes/PresentationStyles.xcscheme): a Presentation module is built, previewed and tested on its own",
            "the scheme PresentationApp builds Apogee, not PresentationApp",
            "the scheme PresentationApp runs PresentationAppTests, BusinessSessionTests: it runs PresentationAppTests alone",
        ])
    }

    @Test("a view without its #Preview fails by name; one preview per view, a private helper left out")
    func viewsArePreviewed() {
        var planted = Planted()
        planted.files["source/presentation/app/Views/Screen.swift"] = """
            import SwiftUI
            public struct Screen: View { var body: some View { Row() } }
            struct Row: View { var body: some View { Text("a") } }
            private struct Helper: View { var body: some View { Text("b") } }
            struct Model: Equatable {}
            #if DEBUG
            #Preview("Read") { Screen() }
            #endif
            """
        planted.files["source/presentation/styles/Components/Empty.swift"] = "import SwiftUI\nstruct Empty: View { var body: some View { Text(\"\") } }\n"
        #expect(planted.violations() == [
            "source/presentation/styles/Components/Empty.swift declares Empty with no #Preview: every view a module draws is previewable",
            "source/presentation/app/Views/Screen.swift: Row has no #Preview",
        ])
        planted.files["source/presentation/app/Views/Screen.swift"]? += "#if DEBUG\n#Preview { Row() }\n#endif\n"
        planted.files["source/presentation/styles/Components/Empty.swift"]? += "#if DEBUG\n#Preview { Empty() }\n#endif\n"
        #expect(planted.violations() == [])
    }

    @Test("previews stay debug-only, macro-only and hermetic")
    func previewsAreHermetic() {
        var planted = Planted()
        planted.files["source/presentation/app/Views/Screen.swift"] = """
            import SwiftUI
            struct Screen: View { var body: some View { Text("a") } }
            #Preview { Screen(model: AppModel(runner: ReadRunner())) }
            struct Screen_Previews: PreviewProvider { static var previews: some View { Screen() } }
            """
        planted.files["source/presentation/app/Previews/Fakes.swift"] = "import BusinessSession\nlet client = ApogeeClient(identity: .init(version: \"0\"))\n"
        #expect(planted.violations() == [
            "source/presentation/app/Previews/Fakes.swift is preview support outside #if DEBUG: previews never ship",
            "source/presentation/app/Previews/Fakes.swift names ApogeeClient: a preview never starts the binary",
            "source/presentation/app/Views/Screen.swift uses PreviewProvider: a view is previewed with #Preview",
            "source/presentation/app/Views/Screen.swift has a #Preview outside #if DEBUG: previews never ship",
            "source/presentation/app/Views/Screen.swift names ReadRunner in its previews: a preview never starts the binary",
        ])
    }

    @Test("views are found as Swift declares them: generic, public, representable; never a private helper or a non-view")
    func declaredViews() {
        let source = """
            public struct ModelsScreen<Downloads: View>: View {
            struct ListPage<Row: Identifiable, Label: View>: View {
            struct MediaPlayer: NSViewRepresentable {
            private struct Hidden: View {
            fileprivate struct AlsoHidden: View {
            struct Box<V: View>: Equatable {
                struct Nested: View {
            struct Plain: Equatable, Sendable {
            """
        #expect(LayeringCheck.declaredViews(in: source) == ["ModelsScreen", "ListPage", "MediaPlayer"])
        #expect(LayeringCheck.constructs("Row", in: "#Preview { Row(model: m) }"))
        #expect(!LayeringCheck.constructs("Row", in: "#Preview { RowLabel() }"))
    }

    @Test("a confirmation dialog's Task that reads its question back fails, by file and line: the dialog's closing clears the question before the Task runs (GUI M20)")
    func dialogsReadingTheirQuestionBack() {
        var planted = Planted()
        let file = "source/presentation/app/Views/Screen.swift"
        planted.files[file] = """
            import SwiftUI
            struct Screen: View {
                @Bindable var model: AppModel
                var body: some View {
                    Text("a").confirmationDialog("Delete?", isPresented: Binding(get: { model.pending != nil }, set: { if !$0 { model.dismissPending() } })) {
                        Button("Delete", role: .destructive) { Task { await model.confirm() } }
                        Button("Delete it and its files") { Task { await model.confirmDelete(purge: true) } }
                        Button("Remove") { Task { await model.confirmRemove(model.pending!) } }
                        Button("Compact it") { Task { await model.confirm(shown) } }
                        Button("Cancel", role: .cancel) { model.dismissPending() }
                    }
                    .confirmationDialog("Forget?", isPresented: $model.forgetting) {
                        Button("Forget every summary") { Task { await model.forget(everything: model.forgetting) } }
                    }
                }
            }
            #if DEBUG
            #Preview { Screen(model: AppModel()) }
            #endif
            """
        let unanswered = { (line: Int, call: String) in
            "\(file):\(line): \(call)(…) in a confirmation dialog's Task is not handed the answer the dialog showed -- its closing clears the question before the Task runs; capture the answer where the button is built (if let answer = …) and hand it in"
        }
        let readBack = { (line: Int, question: String) in
            "\(file):\(line): a confirmation dialog's Task reads \(question) back -- the dialog's closing clears it before the Task runs; hand the Task the answer captured where the button is built"
        }
        #expect(planted.violations() == [
            unanswered(6, "confirm"),
            unanswered(7, "confirmDelete"),
            readBack(8, "pending"),
            unanswered(9, "confirm"),
            readBack(13, "forgetting"),
        ])
    }

    @Test("a dialog whose buttons hand in the answer it was built with holds; so do actions that never read their question, a Task outside any dialog, and code in strings and comments (GUI M20)")
    func dialogsHandingInTheirAnswer() {
        var planted = Planted()
        planted.files["source/presentation/app/Views/Screen.swift"] = """
            import SwiftUI
            struct Screen: View {
                @Bindable var model: AppModel
                var body: some View {
                    VStack {
                        Button("Go { on") { Task { await model.confirm() } }
                    }
                    .confirmationDialog(
                        "Delete \\(model.pending.map { "“\\($0)”" } ?? "")?",
                        isPresented: Binding(get: { model.pending != nil }, set: { if !$0 { model.dismissPending() } }),
                        titleVisibility: .visible
                    ) {
                        if let answer = model.pending {
                            switch answer {
                            case .delete: Button("Delete } it", role: .destructive) { Task { await model.confirm(answer) } }
                            case .purge: Button("Delete it and its files") { Task { await model.confirmDelete(answer, purge: true) } }
                            }
                        }
                        // Not code: Task { await model.confirm() }
                        /* Nor this: Task { await model.confirmDelete() } */
                        Button("Cancel", role: .cancel) { model.dismissPending() }
                    } message: {
                        Text("apogee \\(model.pending?.name ?? "") -- // a string, not a comment")
                    }
                    .confirmationDialog("Forget?", isPresented: $model.forgetting) {
                        Button("Forget every summary", role: .destructive) { Task { await model.forgetRecall() } }
                        Button("Cancel", role: .cancel) { model.forgetting = false }
                    }
                    .confirmationDialog("Remove?", isPresented: .constant(true), presenting: model.removing) { name in
                        Button(#"Remove "\\#(name)""#) { Task { await model.confirmRemove(name) } }
                    }
                }
            }
            #if DEBUG
            #Preview { Screen(model: AppModel()) }
            #endif
            """
        #expect(planted.violations() == [])
    }

    @Test("a command line holding a name, or a name added to one -- a list, a variable or an expression, in any file -- fails by file and line; so does a word added to a line Argv built (GUI M23)")
    func argvNamesOutsideTheBuilder() {
        var planted = Planted()
        let file = "source/business/session/Lines.swift"
        planted.files[file] = """
            import Foundation
            public struct RoleAssignment {
                public let role: String
                public var verb: [String] {
                    role == "chat" ? ["config", "set-default"] : ["config", "set-default-\\(role)"]
                }
                public func arguments(pointingAt backend: String) -> [String] {
                    verb + [backend]
                }
            }
            func ingest(_ collection: String, _ path: String) -> [String] {
                ["embed", "ingest", collection, path]
            }
            func clip(record: String, model: String, markdown: Bool, key: String) -> [[String]] {
                var arguments = ["video", "generate"]
                arguments += ["--from", record]
                arguments.append(model)
                arguments.append(contentsOf: [model])
                let line = Argv.line(["embed", "info"], names: [record])
                return [
                    arguments, line + ["--json"],
                    Argv.line(["embed", "info"], names: [record]) + ["--json"],
                    ["embed", "export",
                     "--format", markdown ? "markdown" : "json"],
                    ["config", "get", "\\(key)"],
                ]
            }
            """
        let holds = { (line: Int, held: String) in
            "\(file):\(line): a command line holds \(held), not string literals alone -- the CLI's parser reads a dash-led word before -- as an option, so a name, path or id goes through Argv.line (its options, then -- and the names)"
        }
        let added = { (line: Int, held: String) in
            "\(file):\(line): \(held) is added to a command line -- the CLI's parser reads a dash-led word before -- as an option, so a name, path or id goes through Argv.line (its options, then -- and the names)"
        }
        let afterBuilt = { (line: Int, words: String) in
            "\(file):\(line): \(words) is added to a line Argv built -- it holds its end of options already, so a word added at its end lands after -- and is read as a name; add an option with Argv.adding"
        }
        let other = "source/presentation/app/ViewModels/Roles.swift"
        planted.files[other] = """
            import BusinessSession
            func lines(_ role: RoleAssignment, backend: String, names: [String], name: String?) -> [[String]] {
                [role.verb + names, ["models", "info"] + (name.map { [$0] } ?? []), role.verb + ["<backend>"]]
            }
            """
        #expect(planted.violations() == [
            added(8, "backend"),
            holds(12, "collection, path"),
            added(16, "record"),
            added(17, "model"),
            added(18, "model"),
            afterBuilt(21, "[\"--json\"]"),
            afterBuilt(22, "[\"--json\"]"),
            holds(24, "markdown ? \"markdown\" : \"json\""),
            holds(25, "\"\\(key)\""),
            "\(other):3: names is added to a command line -- the CLI's parser reads a dash-led word before -- as an option, so a name, path or id goes through Argv.line (its options, then -- and the names)",
            "\(other):3: (name.map { [$0] } ?? []) is added to a command line -- the CLI's parser reads a dash-led word before -- as an option, so a name, path or id goes through Argv.line (its options, then -- and the names)",
        ])
    }

    @Test("the builder's shapes hold, and so do literal lines, a key path opening with its own text, __complete asks, dictionaries, subscripts, strings and comments (GUI M23)")
    func argvBuilderShapesHold() {
        var planted = Planted()
        planted.files["source/business/session/Lines.swift"] = """
            import Foundation
            func lines(collection: String, path: String, name: String, word: String, output: String, rows: [String]) -> [[String]] {
                var options: [Argv.Option] = [.value("-o", output)]
                options.append(.flag("--draft"))
                let table = ["models": 1, "embed": 2]
                _ = table["models"]
                // ["embed", "info", name] is a comment
                _ = "[\\"embed\\", \\(name)]"
                var listing = ["models", "list"]
                listing.append("--all")
                return [
                    Argv.line(["embed", "ingest"], options: [.value("--retriever", word), .flag("--graph")], names: [collection, path]),
                    Argv.adding(["--output-format", "json"], to: Argv.line(["embed", "info"], names: [name])),
                    Argv.line(["video", "generate"], options: options, names: [word]),
                    ["models", "list", "--all"],
                    ["models", "list"] + ["--all"],
                    listing,
                    ["config", "get", "suites.\\(name)"],
                    ["__complete", "embed", "info", "--", word],
                    rows + [name],
                ]
            }
            """
        #expect(planted.violations() == [])
    }

    @Test("the argv rule reads the binary's command words, and a missing list fails rather than passing everything (GUI M23)")
    func argvCommandWords() {
        var planted = Planted()
        planted.files.removeValue(forKey: "tests/presentation/shell/Fixtures/command-words.txt")
        #expect(planted.violations() == [
            "tests/presentation/shell/Fixtures/command-words.txt is missing: the argv rule reads the binary's command words from it"
        ])
    }

    @Test("a layer card that misses a module, or is missing, fails")
    func layerCards() {
        var planted = Planted()
        planted.files["source/presentation/CLAUDE.md"] = "**Modules:** `app`.\n"
        planted.files.removeValue(forKey: "source/data/CLAUDE.md")
        #expect(planted.violations() == [
            "source/data/CLAUDE.md is missing: every layer carries its card",
            "source/presentation/CLAUDE.md names app but the layer's modules are app, styles",
        ])
    }

    @Test("imports are read in every form Swift writes them")
    func importForms() {
        let source = """
            import Foundation
            @testable import PresentationApp
            @preconcurrency import AppKit
            public import DataProtocol
            import struct SwiftUI.Color
              import Observation // indented
            // import NotThis
            let text = "import NorThis"
            """
        #expect(LayeringCheck.importedModules(in: source) == [
            "Foundation", "PresentationApp", "AppKit", "DataProtocol", "SwiftUI", "Observation",
        ])
    }
}

extension Planted {
    /// The miniature with its lower layers carved into ApogeeKit (GUI 7d):
    /// `InfrastructureProcess`, `DataProtocol` and `BusinessSession` are the
    /// package's targets and tests, the project's frameworks link their
    /// products, the application links the products they reach, and the
    /// sample imports the kit.
    static func kit() -> Planted {
        var planted = Planted()
        let moved = ["InfrastructureProcess", "DataProtocol", "BusinessSession"]
        planted.targets.removeAll { moved.contains($0.name) || moved.map { $0 + "Tests" }.contains($0.name) }
        planted.schemeTestables?.removeAll { moved.map { $0 + "Tests" }.contains($0) }
        planted.change("PresentationApp") {
            $0.dependencies = [.init(name: "PresentationStyles", isProduct: false), .init(name: "BusinessSession", isProduct: true)]
            $0.linked = ["PresentationStyles"]
            $0.linkedProducts = ["BusinessSession"]
        }
        planted.change("Apogee") {
            $0.dependencies = [.init(name: "PresentationApp", isProduct: false)]
                + moved.map { .init(name: $0, isProduct: true) }
            $0.linkedProducts = moved
            $0.embedded = ["PresentationApp", "PresentationStyles"]
        }
        planted.packageReferences = [.local("../../..")]
        planted.package = ModuleMap.Package(
            name: "ApogeeKit",
            targets: [
                .init(name: "InfrastructureProcess", kind: "regular", path: "lib/src/darwin/source/infrastructure/process"),
                .init(name: "DataProtocol", kind: "regular", path: "lib/src/darwin/source/data/protocol"),
                .init(
                    name: "BusinessSession", kind: "regular", path: "lib/src/darwin/source/business/session",
                    dependencies: ["InfrastructureProcess", "DataProtocol"]),
                .init(
                    name: "InfrastructureProcessTests", kind: "test", path: "lib/src/darwin/tests/infrastructure/process",
                    dependencies: ["InfrastructureProcess"]),
                .init(
                    name: "DataProtocolTests", kind: "test", path: "lib/src/darwin/tests/data/protocol",
                    dependencies: ["DataProtocol"], exclude: ["Fixtures"]),
                .init(
                    name: "BusinessSessionTests", kind: "test", path: "lib/src/darwin/tests/business/session",
                    dependencies: ["BusinessSession"]),
            ],
            products: moved.map { .init(name: $0, targets: [$0]) } + [.init(name: "ApogeeKit", targets: moved)])
        planted.files["samples/apogee-kit-sample/Package.swift"] = "import PackageDescription\n"
        planted.files["samples/apogee-kit-sample/Sources/apogee-kit-sample/main.swift"] =
            "import BusinessSession\nimport DataProtocol\nimport Foundation\n"
        planted.files["samples/apogee-kit-sample/Tests/SampleTests/SampleTests.swift"] = "import Testing\nimport BusinessSession\n"
        return planted
    }

    /// The kit's manifest with `name`'s target changed by `change`.
    mutating func changeKit(_ name: String, _ change: (inout ModuleMap.Package.Target) -> Void) {
        guard let package else { return }
        var targets = package.targets
        if let index = targets.firstIndex(where: { $0.name == name }) {
            var target = targets[index]
            change(&target)
            targets[index] = target
        }
        self.package = ModuleMap.Package(
            name: package.name, dependencies: package.dependencies, targets: targets, products: package.products)
    }
}

extension ModuleMap.Package.Target {
    /// The same target with other dependencies, excludes or unsafe settings.
    func with(dependencies: [String]? = nil, exclude: [String]? = nil, unsafe: [String]? = nil) -> Self {
        .init(
            name: name, kind: kind, path: path, dependencies: dependencies ?? self.dependencies,
            exclude: exclude ?? self.exclude, unsafe: unsafe ?? self.unsafe)
    }
}

@Suite("The layering check reads both maps: ApogeeKit and the project (GUI 7d)")
struct LayeringPackageTests {
    @Test("the miniature carved into ApogeeKit is clean before anything is planted")
    func kitBaselineIsClean() {
        #expect(Planted.kit().violations() == [])
    }

    @Test("a remote package, another local one, or ApogeeKit twice fails; the project references ApogeeKit alone")
    func references() {
        var planted = Planted.kit()
        planted.packageReferences += [.remote("https://github.com/someone/kit.git"), .local("../vendor"), .local("../../..")]
        #expect(planted.violations() == [
            "Apogee.xcodeproj references the remote package https://github.com/someone/kit.git: the one package it references is ApogeeKit, by its local path ../../..",
            "Apogee.xcodeproj references the package at ../vendor: the one package it references is ApogeeKit, at the repository root (../../..)",
            "Apogee.xcodeproj references ApogeeKit 2 times: it references it once",
        ])
    }

    @Test("a package dependency, a plugin or binary target, unsafeFlags or linkerSettings fails")
    func manifestStandsAlone() throws {
        var planted = Planted.kit()
        let package = try #require(planted.package)
        planted.package = ModuleMap.Package(
            name: package.name, dependencies: 1,
            targets: package.targets + [
                .init(name: "Generator", kind: "plugin", path: "Plugins/Generator"),
                .init(name: "Prebuilt", kind: "binary", path: "Prebuilt.xcframework"),
            ],
            products: package.products)
        planted.changeKit("DataProtocol") { $0 = $0.with(unsafe: ["linkerSettings", "unsafeFlags"]) }
        #expect(planted.violations() == [
            "ApogeeKit declares 1 package dependencies: it depends on nothing, so an app embedding it takes nothing else",
            "ApogeeKit's DataProtocol sets linkerSettings: the package builds with nothing from outside it",
            "ApogeeKit's DataProtocol sets unsafeFlags: the package builds with nothing from outside it",
            "ApogeeKit declares the plugin target Generator: the package holds modules and their tests alone -- no plugin, binary, executable or macro",
            "ApogeeKit declares the binary target Prebuilt: the package holds modules and their tests alone -- no plugin, binary, executable or macro",
        ])
    }

    @Test("a Presentation or DataPreferences target in the package fails, and so does one misplaced or misnamed, by target")
    func packagePlacement() throws {
        var planted = Planted.kit()
        let package = try #require(planted.package)
        planted.package = ModuleMap.Package(
            name: package.name,
            targets: package.targets + [
                .init(name: "PresentationExtra", kind: "regular", path: "lib/src/darwin/source/presentation/extra"),
                .init(name: "DataPreferences", kind: "regular", path: "lib/src/darwin/source/data/preferences"),
                .init(name: "Helpers", kind: "regular", path: "Sources/Helpers"),
            ],
            products: package.products)
        planted.changeKit("DataProtocol") { $0 = .init(name: "Protocol", kind: "regular", path: $0.path) }
        planted.files["source/data/CLAUDE.md"] = "**Modules:** `protocol`, `preferences`.\n"
        let violations = planted.violations()
        #expect(violations.contains("ApogeeKit's Protocol is at lib/src/darwin/source/data/protocol, so it must be named DataProtocol"))
        #expect(violations.contains(
            "ApogeeKit's PresentationExtra is presentation: the package holds Infrastructure, Data and Business alone, and Presentation stays in the project"))
        #expect(violations.contains(
            "ApogeeKit holds DataPreferences: the app's own settings stay in the project, and an embedder keeps its own"))
        #expect(violations.contains("ApogeeKit's Helpers is at Sources/Helpers, not lib/src/darwin/source/<layer>/<package>/"))
    }

    @Test("an upward edge across the maps fails, and so does a package target leaning on the project")
    func edgesAcrossTheMaps() {
        var planted = Planted.kit()
        planted.changeKit("DataProtocol") { $0 = $0.with(dependencies: ["BusinessSession"]) }
        planted.changeKit("InfrastructureProcess") { $0 = $0.with(dependencies: ["PresentationStyles"]) }
        #expect(planted.violations() == [
            "ApogeeKit's InfrastructureProcess depends on PresentationStyles, a target of the project: the package stands alone",
            "upward edge: DataProtocol (data) depends on BusinessSession (business) -- dependencies point down",
        ])
    }

    @Test("a UI framework imported in a package target fails, as anywhere below Presentation")
    func uiImportInThePackage() {
        var planted = Planted.kit()
        planted.files["source/data/protocol/MachineProtocol.swift"] = "import SwiftUI\n"
        #expect(planted.violations() == [
            "source/data/protocol/MachineProtocol.swift imports SwiftUI: ApogeeKit's DataProtocol imports no UI framework, so an app embedding it takes none (ADR 0005)"
        ])
    }

    @Test("7e: a module below Presentation that the project builds beside ApogeeKit fails, unless it is the Mac's own -- the client core has one copy")
    func lowerModulesLiveInTheKit() {
        var mine = Planted.kit()
        mine.targets.append(Planted.framework("BusinessServer", "source/business/server", []))
        mine.targets.append(Planted.test("BusinessServerTests", "tests/business/server"))
        mine.schemeTestables? += ["BusinessServerTests"]
        mine.files["source/business/server/ServerVerbs.swift"] = "import Foundation\n"
        mine.files["source/business/CLAUDE.md"] = "**Modules:** `session`, `server`.\n"
        mine.change("Apogee") { $0.embedded.append("BusinessServer") }
        mine.change("PresentationApp") {
            $0.dependencies.append(.init(name: "BusinessServer", isProduct: false))
            $0.linked.append("BusinessServer")
        }
        #expect(mine.violations() == [], "the server window's own business module is the Mac's own")

        var copy = mine
        copy.targets.append(Planted.framework("BusinessHelpers", "source/business/helpers", []))
        copy.targets.append(Planted.test("BusinessHelpersTests", "tests/business/helpers"))
        copy.schemeTestables? += ["BusinessHelpersTests"]
        copy.files["source/business/helpers/Helpers.swift"] = "import Foundation\n"
        copy.files["source/business/CLAUDE.md"] = "**Modules:** `session`, `server`, `helpers`.\n"
        copy.change("Apogee") { $0.embedded.append("BusinessHelpers") }
        copy.change("PresentationApp") {
            $0.dependencies.append(.init(name: "BusinessHelpers", isProduct: false))
            $0.linked.append("BusinessHelpers")
        }
        #expect(copy.violations() == [
            "BusinessHelpers is a framework of the project at source/business/helpers: a module below Presentation is a target of ApogeeKit, the one client core -- the project keeps only the Mac's own (BusinessDevice, BusinessServer, DataPreferences; ADR 0005)"
        ])
    }

    @Test("a folder built by both a package target and a framework target fails: one copy")
    func folderBuiltTwice() {
        var planted = Planted.kit()
        planted.targets.append(Planted.framework("DataProtocol", "source/data/protocol"))
        let violations = planted.violations()
        #expect(violations.contains(
            "source/data/protocol is built by both ApogeeKit's DataProtocol and the project's DataProtocol: a module lives in the package or the project, never both"))
    }

    @Test("a listening call in a package source fails by file and line; one in a comment or string does not")
    func neverListens() {
        var planted = Planted.kit()
        planted.files["source/infrastructure/process/Server.swift"] = """
            import Foundation
            // listen( in a comment, "bind(" in a string
            let fd = socket(AF_INET, SOCK_STREAM, 0)
            _ = listen(fd, 5)
            let listener = try NWListener(using: .tcp)
            """
        #expect(planted.violations() == [
            "source/infrastructure/process/Server.swift:4: names listen( -- ApogeeKit makes outbound connections only, so an app embedding it never listens",
            "source/infrastructure/process/Server.swift:5: names NWListener -- ApogeeKit makes outbound connections only, so an app embedding it never listens",
        ])
    }

    @Test("the app links exactly the per-module products it needs, never the umbrella beside them")
    func appLinksProducts() {
        var planted = Planted.kit()
        planted.change("Apogee") {
            $0.linkedProducts.removeAll { $0 == "DataProtocol" }
            $0.linkedProducts.append("ApogeeKit")
            $0.dependencies.append(.init(name: "ApogeeKit", isProduct: true))
        }
        #expect(planted.violations() == [
            "Apogee links the umbrella product ApogeeKit: the app links each module's own product, so one copy of each is embedded",
            "Apogee does not link ApogeeKit's DataProtocol, which it needs at run time: Xcode embeds the products the application links",
        ])
        var extra = Planted.kit()
        extra.package = ModuleMap.Package(
            name: "ApogeeKit",
            targets: extra.package!.targets + [
                .init(name: "DataDiscovery", kind: "regular", path: "lib/src/darwin/source/data/discovery"),
                .init(name: "DataDiscoveryTests", kind: "test", path: "lib/src/darwin/tests/data/discovery", dependencies: ["DataDiscovery"]),
            ],
            products: extra.package!.products.map { $0.name == "ApogeeKit" ? .init(name: "ApogeeKit", targets: $0.targets + ["DataDiscovery"]) : $0 }
                + [.init(name: "DataDiscovery", targets: ["DataDiscovery"])])
        extra.files["source/data/CLAUDE.md"] = "**Modules:** `protocol`, `discovery`.\n"
        extra.change("Apogee") { $0.linkedProducts.append("DataDiscovery") }
        #expect(extra.violations() == ["Apogee links ApogeeKit's DataDiscovery, which nothing it links needs"])
    }

    @Test("a package module without its product, or left out of the umbrella, or without its tests, fails")
    func productsAndTests() throws {
        var planted = Planted.kit()
        let package = try #require(planted.package)
        planted.package = ModuleMap.Package(
            name: package.name,
            targets: package.targets.filter { $0.name != "DataProtocolTests" },
            products: package.products.filter { $0.name != "DataProtocol" }.map {
                $0.name == "ApogeeKit" ? .init(name: "ApogeeKit", targets: ["InfrastructureProcess", "BusinessSession"]) : $0
            })
        #expect(planted.violations() == [
            "ApogeeKit has no product DataProtocol holding DataProtocol alone: the app links one product per module",
            "ApogeeKit's umbrella product leaves out DataProtocol: an embedder takes every module through it",
            "DataProtocol has no test bundle at tests/data/protocol/",
        ])
    }

    @Test("the sample imports only the kit's modules, Foundation and Testing; a sample with no source fails")
    func sampleImports() {
        var planted = Planted.kit()
        planted.files["samples/apogee-kit-sample/Sources/apogee-kit-sample/main.swift"] = "import SwiftUI\nimport PresentationApp\nimport BusinessSession\n"
        #expect(planted.violations() == [
            "samples/apogee-kit-sample/Sources/apogee-kit-sample/main.swift imports SwiftUI: the sample uses ApogeeKit's modules, Foundation and Testing alone",
            "samples/apogee-kit-sample/Sources/apogee-kit-sample/main.swift imports PresentationApp: the sample uses ApogeeKit's modules, Foundation and Testing alone",
        ])
        planted.files = planted.files.filter { !$0.key.hasPrefix("samples/") }
        #expect(planted.violations() == [
            "samples/apogee-kit-sample/ holds no Swift source: the kit's sample proves it builds outside the app"
        ])
    }
}
