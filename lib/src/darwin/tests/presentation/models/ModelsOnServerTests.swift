import BusinessReads
import Foundation
import InfrastructureProcess
import Testing

@testable import PresentationModels

/// Models against a server (GUI 7c): its paths are the server's -- Show in
/// Finder is never offered for them -- and an adapter is a path there, typed.
@Suite("Models on a server", .timeLimit(.minutes(1)))
@MainActor
struct ModelsOnServerTests {
    static let server = URL(string: "apogee-server://lab")!

    @Test("the library and the store know they are on a server")
    func reach() async {
        let models = ModelsViewModel(runner: ScriptedRunner())
        await models.connect(binary: Self.server)
        #expect(models.reach.onServer)
        let store = StoreViewModel(runner: ScriptedRunner())
        await store.connect(binary: Self.server)
        #expect(store.reach.onServer)
        let here = StoreViewModel(runner: ScriptedRunner())
        await here.connect(binary: URL(fileURLWithPath: "/usr/local/bin/apogee"))
        #expect(!here.reach.onServer)
    }

    @Test("an adapter typed for the server goes into the set-backend line as typed")
    func adapterTyped() {
        var form = AdaptersForm(backend: "local", backendType: "llama.cpp", adapters: [])
        form.add("")
        form.entries[0].path = "~/adapters/support.gguf"
        #expect(form.arguments.contains("~/adapters/support.gguf"))
    }
}
