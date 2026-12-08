import Foundation
import Testing

@testable import apogee_kit_sample

/// The sample's own test, hermetic: its options read as a person types them.
/// Its run against a binary is a scripted step where one is at hand.
@Suite("apogee-kit-sample's options")
struct OptionsTests {
    @Test("a binary, a backend and a prompt; none of them is needed")
    func read() throws {
        let options = try Options(["--binary", "/opt/apogee", "--backend", "mock", "--prompt", "hi"])
        #expect(options.binary?.path == "/opt/apogee" && options.backend == "mock" && options.prompt == "hi")
        let bare = try Options([])
        #expect(bare.binary == nil && bare.backend == nil && !bare.prompt.isEmpty)
    }

    @Test("an unknown flag, or one without its value, is refused")
    func refused() {
        #expect(throws: Failure.self) { try Options(["--model", "x"]) }
        #expect(throws: Failure.self) { try Options(["--binary"]) }
    }
}
