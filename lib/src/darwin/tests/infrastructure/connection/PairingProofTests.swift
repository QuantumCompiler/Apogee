import InfrastructureConnection
import Testing

@Suite("PairingProof")
struct PairingProofTests {
    @Test("the code's normal form: upper-cased, dashes and spaces dropped, O as 0, I and L as 1")
    func normalForm() {
        #expect(PairingProof.normalForm("k7m2q-8xr4t") == "K7M2Q8XR4T")
        #expect(PairingProof.normalForm("ol i-AB CD") == "011ABCD")
    }

    @Test("the proof is HMAC-SHA256 of the pin under the code's verifier, lower-case hex -- as openssl computes it")
    func proof() {
        let pin = "sha256//9ndc7uEkofq0oETc9vPC5bEqGudngHxu6uBEHnfb8oM="
        #expect(PairingProof.verifier("K7M2Q-8XR4T") == "2d56e42cd94bfa4a6a67ea52c0eb8d754e489b6e6241129c5f7402fcfcc45af7")
        #expect(PairingProof.proof(code: "k7m2q 8xr4t", pin: pin) == "188819eb2f789a17dfd83db4dfea022614a3a4ec3d47fe5f92fd6d3768f99078")
    }

    @Test("bound to the pin: another certificate's pin makes another proof")
    func boundToThePin() {
        #expect(PairingProof.proof(code: "K7M2Q-8XR4T", pin: "sha256//a") != PairingProof.proof(code: "K7M2Q-8XR4T", pin: "sha256//b"))
    }
}
