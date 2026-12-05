#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

/// The server's TLS identity (59a): a certificate and its private key, and
/// the pin a paired device trusts it by.
///
/// **Where it comes from.** Either the person supplies a pair (`serve
/// --tls-cert/--tls-key`, or the config's `serve.tls_cert`/`serve.tls_key`),
/// or Apogee makes one: ECDSA P-256, self-signed, valid ten years, the host
/// name its subject, written to `<config dir>/tls/identity-key.pem` (`0600`)
/// and `identity-cert.pem` the first time a TLS serve or `devices pair` needs
/// it -- never seeded, so a standalone install has neither. Deleting the pair
/// makes a new one, and every device then pairs again.
///
/// **The pin** is the SHA-256 of the certificate's public key (its
/// SubjectPublicKeyInfo), base64, written `sha256//<base64>` -- the form
/// curl's `--pinnedpubkey` checks. A renewal on the same key keeps every
/// pairing.
///
/// **The private key is a secret** (CLAUDE.md -> Secrets are unleakable by
/// construction): it is written `0600` before its first byte, a key readable
/// beyond its owner is refused naming `chmod 600`, and `Identity` is a value
/// nothing serializes -- what a listing, a route or a log line may carry
/// about it is the pin and the paths.
///
/// One library, mbedTLS, fetched never found (`cmake/ApogeeDependencies.cmake`),
/// so all five targets make and read the same identity. Linked by `httpserver`
/// and `cli` alone.
namespace apogee::tls {

inline constexpr std::string_view kTlsDirName = "tls";
inline constexpr std::string_view kIdentityKeyFileName = "identity-key.pem";
inline constexpr std::string_view kIdentityCertFileName = "identity-cert.pem";
/// The pin's prefix: what `curl --pinnedpubkey` reads.
inline constexpr std::string_view kPinPrefix = "sha256//";

/// A TLS identity that cannot be made, read or used, said in a sentence.
class TlsError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// `<dir of config_path>/tls`.
[[nodiscard]] std::filesystem::path tls_dir(const std::filesystem::path& config_path);
/// `<dir of config_path>/tls/identity-key.pem`.
[[nodiscard]] std::filesystem::path identity_key_path(const std::filesystem::path& config_path);
/// `<dir of config_path>/tls/identity-cert.pem`.
[[nodiscard]] std::filesystem::path identity_cert_path(const std::filesystem::path& config_path);

struct Identity {
    /// The certificate, PEM.
    std::string certificate_pem{};
    /// The private key, PEM. Handed to the listener and nowhere else.
    std::string private_key_pem{};
    /// `sha256//<base64>` of the certificate's public key.
    std::string pin{};
    std::filesystem::path certificate_path{};
    std::filesystem::path key_path{};
    /// The person's own pair, not Apogee's self-signed one.
    bool supplied = false;
    /// Made by this call: the self-signed pair did not exist before.
    bool generated = false;
};

/// The self-signed identity beside the config when both files exist, else
/// nullopt. Throws TlsError when they exist but cannot be read, do not
/// match, or the key is readable beyond its owner.
[[nodiscard]] std::optional<Identity> load_self_signed(const std::filesystem::path& config_path);

/// The self-signed identity, made first when neither file exists: subject
/// `CN=<subject_host>` (cut to letters, digits, `.` and `-`; `apogee` when
/// nothing is left). Throws TlsError as `load_self_signed` does, or when
/// only one of the two files exists (refused, never overwritten).
[[nodiscard]] Identity load_or_create_self_signed(const std::filesystem::path& config_path,
                                                  std::string_view subject_host);

/// A supplied pair. Throws TlsError when either cannot be read, the key is
/// readable beyond its owner (naming `chmod 600 <key>`), or the key is not
/// the certificate's.
[[nodiscard]] Identity load_supplied(const std::filesystem::path& certificate_path,
                                     const std::filesystem::path& key_path);

/// The pin of the first certificate in `certificate_pem`. Throws TlsError
/// when it is not a certificate.
[[nodiscard]] std::string pin_of(std::string_view certificate_pem);

/// Why `key` may not be used -- it is readable by its group or by others --
/// naming the `chmod 600` that fixes it, or empty. Empty where the platform
/// has no POSIX modes.
[[nodiscard]] std::string key_mode_refusal(const std::filesystem::path& key);

/// Makes the process ready for TLS 1.3 (PSA crypto, initialised once).
/// Safe to call any number of times, from any thread. Throws TlsError when
/// it cannot.
void initialize_crypto();

/// `count` bytes from mbedTLS's CTR-DRBG, seeded from the OS's entropy.
/// Throws TlsError when the generator cannot be seeded.
[[nodiscard]] std::string random_bytes(std::size_t count);

/// HMAC-SHA256 of `message` under `key`, lower-case hex.
[[nodiscard]] std::string hmac_sha256_hex(std::string_view key, std::string_view message);

}  // namespace apogee::tls
