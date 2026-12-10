import BusinessReads
import DataPreferences
import DataProtocol
import Foundation
import PresentationSession
import Testing

@testable import PresentationSessions

/// The CLI's APG-28: a base (pretrained) model is registered all the same --
/// training starts from one -- but `models list` marks it `base_model`, and
/// the app's chat pickers flag it and never choose it on the person's
/// behalf. The binary decides from the model's files; the app only reads the
/// field. Over a `models list` recorded from the built binary
/// (`store-list-base-model`): an F16 of `google/gemma-4-12B`, a base model,
/// beside its instruction-tuned release.
@Suite("BaseModelChoices", .timeLimit(.minutes(1)))
@MainActor
struct BaseModelChoicesTests {
    func library(models: String) async -> SessionLibraryViewModel {
        let runner = ScriptedRunner()
        runner.reading(["chats", "list"], #"{"object":"list","data":[]}"#)
        runner.reading(["models", "list"], models)
        runner.commanding(["config", "get", "suites"], .done(stdout: "duo\n"))
        runner.commanding(["config", "get", "models.default_suite"], .done(stdout: "\n"))
        let starter = ScriptedStarter(sessions: [ScriptedSession(), ScriptedSession(), ScriptedSession()])
        let library = SessionLibraryViewModel(starter: starter, runner: runner, preferences: Preferences(store: MemoryStore()))
        await library.start(inView: true)
        return library
    }

    @Test("the settings sheet and the execute door offer a base model flagged, and a new session keeps the flag")
    func flagged() async {
        let library = await library(models: SessionChatChoicesTests.recorded("store-list-base-model"))
        #expect(library.current.modelChoices == ["gemma-4-12B-F16", "gemma-4-12B-it-F16"], "offered: a person may want one")
        #expect(library.current.baseModelChoices == ["gemma-4-12B-F16"])
        #expect(library.current.modelChoiceLabel("gemma-4-12B-F16") == "gemma-4-12B-F16 (base)")
        #expect(library.current.modelChoiceLabel("gemma-4-12B-it-F16") == "gemma-4-12B-it-F16")
        await library.newSession()
        #expect(library.current.modelChoiceLabel("gemma-4-12B-F16") == "gemma-4-12B-F16 (base)", "the next session's sheet flags it too")
        await library.openExecuteDoor()
        #expect(library.modelChoiceLabel("gemma-4-12B-F16") == "gemma-4-12B-F16 (base)")
        #expect(library.modelChoiceLabel("gemma-4-12B-it-F16") == "gemma-4-12B-it-F16")
    }

    @Test("a picker choosing on the person's behalf never chooses a base model; with only base models it leaves the CLI's default")
    func neverTheDefault() async {
        let library = await library(models: SessionChatChoicesTests.recorded("store-list-base-model"))
        #expect(library.modelChoices.first == "gemma-4-12B-F16", "the list's order is kept")
        #expect(library.suggestedModel == "gemma-4-12B-it-F16")
        let onlyBase = #"{"object":"list","data":[{"backend":"gemma-4-12B-F16","backend_type":"llamacpp","model":"gemma-4-12B-F16.gguf","base_model":true}]}"#
        let bare = await self.library(models: onlyBase)
        #expect(bare.modelChoices == ["gemma-4-12B-F16"])
        #expect(bare.suggestedModel == "", "the configured default, the CLI's to resolve")
    }

    @Test("a binary before APG-28 states no base model: every choice reads as it always did")
    func olderBinary() async {
        let library = await library(models: SessionChatChoicesTests.recorded("store-list-kinds-registered"))
        #expect(library.current.baseModelChoices.isEmpty)
        #expect(library.current.modelChoices.map(library.current.modelChoiceLabel) == library.current.modelChoices)
        #expect(library.suggestedModel == library.modelChoices.first)
    }
}
