import Foundation
import InfrastructureConnection
import Testing

@Suite("CertificatePin")
struct CertificatePinTests {
    /// Made by openssl for the test: CN=studio.local, P-256, and its pin as
    /// `openssl x509 -pubkey | openssl pkey -pubin -outform der | sha256 | base64` says.
    static let ecCertificate = "MIIBYTCCAQigAwIBAgIUYt/L/3Uk7jSXsadyAGM3gLsRTk4wCgYIKoZIzj0EAwIwFzEVMBMGA1UEAwwMc3R1ZGlvLmxvY2FsMB4XDTI2MTIwODA0MDYwOFoXDTM2MTIwNTA0MDYwOFowFzEVMBMGA1UEAwwMc3R1ZGlvLmxvY2FsMFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE+WNpVSf7yqqM+6eDRQX3tnd4ZESfvMMgS5cPI7KXSWxFVKP2TTs6W/JflucCq5Uulx5xo8YLA5/WokK4ergXsKMyMDAwHQYDVR0OBBYEFPL1+xLu2Fe8E9fw7yxqcP0nov1KMA8GA1UdEwEB/wQFMAMBAf8wCgYIKoZIzj0EAwIDRwAwRAIgat+aXp2kCsAtt7R36bkz9X/XrRBga7Hz4uOs0afP0scCIBDo1MeM7ATBCAVIgtVh81Rb9ibH5A6wjeB4tKbvTOS/"
    static let ecPin = "sha256//fkM6djHw7+k7urJL00k6rqf03M2rUMb57b2uFpMeJDY="

    @Test("a P-256 certificate's pin is the SHA-256 of its SubjectPublicKeyInfo, as curl --pinnedpubkey checks")
    func ecPin() throws {
        let der = try #require(Data(base64Encoded: Self.ecCertificate))
        #expect(CertificatePin.pin(ofCertificate: der) == Self.ecPin)
    }

    @Test("an RSA certificate -- a person's own -- pins the same way")
    func rsaPin() throws {
        let der = try #require(Data(base64Encoded: RSAVector.certificate))
        #expect(CertificatePin.pin(ofCertificate: der) == RSAVector.pin)
    }

    @Test("what is not a certificate has no pin")
    func notACertificate() {
        #expect(CertificatePin.pin(ofCertificate: Data("hello".utf8)) == nil)
        #expect(CertificatePin.pin(ofCertificate: Data()) == nil)
    }

    @Test("the pin's first three groups, spaced, for a person to compare")
    func firstGroups() {
        #expect(CertificatePin.firstGroups(of: "sha256//9ndc7uEkofq0oETc9vPC5bEqGudngHxu6uBEHnfb8oM=") == "sha256//9ndc 7uEk ofq0 …")
    }
}
