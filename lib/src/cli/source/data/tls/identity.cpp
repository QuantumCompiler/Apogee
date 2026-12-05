#include "tls/identity.h"

#include <mbedtls/base64.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <utility>

#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "contracts/suggested_command.h"

namespace apogee::tls {
namespace {

constexpr int kValidityYears = 10;
constexpr std::size_t kPemBufferBytes = 4096;
constexpr std::size_t kDerBufferBytes = 1024;

/// A seeded CTR-DRBG, freed with its entropy source.
class Generator {
public:
    Generator() {
        mbedtls_entropy_init(&entropy_);
        mbedtls_ctr_drbg_init(&drbg_);
        constexpr std::string_view kPersonalization = "apogee-tls";
        if (mbedtls_ctr_drbg_seed(&drbg_, mbedtls_entropy_func, &entropy_,
                                  reinterpret_cast<const unsigned char*>(kPersonalization.data()),
                                  kPersonalization.size()) != 0) {
            mbedtls_ctr_drbg_free(&drbg_);
            mbedtls_entropy_free(&entropy_);
            throw TlsError("could not seed the random number generator from the OS's entropy");
        }
    }

    ~Generator() {
        mbedtls_ctr_drbg_free(&drbg_);
        mbedtls_entropy_free(&entropy_);
    }

    Generator(const Generator&) = delete;
    Generator& operator=(const Generator&) = delete;
    Generator(Generator&&) = delete;
    Generator& operator=(Generator&&) = delete;

    [[nodiscard]] mbedtls_ctr_drbg_context* drbg() noexcept {
        return &drbg_;
    }

private:
    mbedtls_entropy_context entropy_{};
    mbedtls_ctr_drbg_context drbg_{};
};

/// A key context, freed at scope end.
struct Key {
    Key() {
        mbedtls_pk_init(&pk);
    }

    ~Key() {
        mbedtls_pk_free(&pk);
    }

    Key(const Key&) = delete;
    Key& operator=(const Key&) = delete;
    Key(Key&&) = delete;
    Key& operator=(Key&&) = delete;
    mbedtls_pk_context pk{};
};

/// A certificate chain, freed at scope end.
struct Chain {
    Chain() {
        mbedtls_x509_crt_init(&crt);
    }

    ~Chain() {
        mbedtls_x509_crt_free(&crt);
    }

    Chain(const Chain&) = delete;
    Chain& operator=(const Chain&) = delete;
    Chain(Chain&&) = delete;
    Chain& operator=(Chain&&) = delete;
    mbedtls_x509_crt crt{};
};

/// A certificate being written, freed at scope end.
struct Writer {
    Writer() {
        mbedtls_x509write_crt_init(&crt);
    }

    ~Writer() {
        mbedtls_x509write_crt_free(&crt);
    }

    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    Writer(Writer&&) = delete;
    Writer& operator=(Writer&&) = delete;
    mbedtls_x509write_cert crt{};
};

std::string read_file(const std::filesystem::path& path, std::string_view what) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        throw TlsError("could not read the " + std::string{what} + " at " + path.string());
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

/// mbedTLS reads PEM with its terminating NUL counted.
const unsigned char* pem_bytes(const std::string& pem) noexcept {
    return reinterpret_cast<const unsigned char*>(pem.c_str());
}

void parse_certificate(Chain& chain, const std::string& pem, std::string_view where) {
    if (mbedtls_x509_crt_parse(&chain.crt, pem_bytes(pem), pem.size() + 1) != 0) {
        throw TlsError(std::string{where} + " is not a PEM certificate");
    }
}

void parse_key(Key& key, const std::string& pem, std::string_view where, Generator& generator) {
    if (mbedtls_pk_parse_key(&key.pk, pem_bytes(pem), pem.size() + 1, nullptr, 0,
                             mbedtls_ctr_drbg_random, generator.drbg()) != 0) {
        throw TlsError(std::string{where} +
                       " is not an unencrypted PEM private key (a key with a passphrase is not "
                       "supported)");
    }
}

std::string pin_of_chain(const Chain& chain) {
    std::array<unsigned char, kDerBufferBytes> der{};
    // Written at the END of the buffer; the length says where it starts.
    const int length = mbedtls_pk_write_pubkey_der(&chain.crt.pk, der.data(), der.size());
    if (length <= 0) {
        throw TlsError("could not read the certificate's public key");
    }
    std::array<unsigned char, 32> digest{};
    if (mbedtls_sha256(der.data() + der.size() - static_cast<std::size_t>(length),
                       static_cast<std::size_t>(length), digest.data(), 0) != 0) {
        throw TlsError("could not hash the certificate's public key");
    }
    std::array<unsigned char, 64> encoded{};
    std::size_t written = 0;
    if (mbedtls_base64_encode(encoded.data(), encoded.size(), &written, digest.data(),
                              digest.size()) != 0) {
        throw TlsError("could not encode the certificate's pin");
    }
    return std::string{kPinPrefix} +
           std::string{reinterpret_cast<const char*>(encoded.data()), written};
}

/// The pair as files, read, matched and pinned.
Identity read_pair(const std::filesystem::path& certificate_path,
                   const std::filesystem::path& key_path, bool supplied) {
    if (const std::string refusal = key_mode_refusal(key_path); !refusal.empty()) {
        throw TlsError(refusal);
    }
    Identity identity;
    identity.certificate_pem = read_file(certificate_path, "TLS certificate");
    identity.private_key_pem = read_file(key_path, "TLS private key");
    identity.certificate_path = certificate_path;
    identity.key_path = key_path;
    identity.supplied = supplied;

    Generator generator;
    Chain chain;
    parse_certificate(chain, identity.certificate_pem, certificate_path.string());
    Key key;
    parse_key(key, identity.private_key_pem, key_path.string(), generator);
    if (mbedtls_pk_check_pair(&chain.crt.pk, &key.pk, mbedtls_ctr_drbg_random, generator.drbg()) !=
        0) {
        throw TlsError("the private key at " + key_path.string() +
                       " is not the key of the certificate at " + certificate_path.string());
    }
    identity.pin = pin_of_chain(chain);
    return identity;
}

std::string subject_name(std::string_view host) {
    std::string cleaned;
    for (const char c : host) {
        const bool kept = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          (c >= '0' && c <= '9') || c == '.' || c == '-';
        if (kept) {
            cleaned += c;
        }
        if (cleaned.size() >= 63) {
            break;
        }
    }
    return "CN=" + (cleaned.empty() ? std::string{"apogee"} : cleaned);
}

/// `YYYYMMDDHHMMSS`, UTC, `years` from now.
std::string validity_time(int years) {
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    utc.tm_year += years;
    std::ostringstream out;
    out << std::put_time(&utc, "%Y%m%d%H%M%S");
    return out.str();
}

/// A fresh key and its self-signed certificate, as PEM.
std::pair<std::string, std::string> make_self_signed(std::string_view host) {
    initialize_crypto();
    Generator generator;
    Key key;
    if (mbedtls_pk_setup(&key.pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) != 0 ||
        mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key.pk),
                            mbedtls_ctr_drbg_random, generator.drbg()) != 0) {
        throw TlsError("could not generate the TLS identity's key");
    }
    std::array<unsigned char, kPemBufferBytes> key_pem{};
    if (mbedtls_pk_write_key_pem(&key.pk, key_pem.data(), key_pem.size()) != 0) {
        throw TlsError("could not write the TLS identity's key");
    }

    Writer writer;
    const std::string subject = subject_name(host);
    std::string serial = random_bytes(16);
    serial[0] = static_cast<char>(static_cast<unsigned char>(serial[0]) & 0x7FU);
    mbedtls_x509write_crt_set_version(&writer.crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&writer.crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&writer.crt, &key.pk);
    mbedtls_x509write_crt_set_issuer_key(&writer.crt, &key.pk);
    const std::string not_before = validity_time(0);
    const std::string not_after = validity_time(kValidityYears);
    if (mbedtls_x509write_crt_set_subject_name(&writer.crt, subject.c_str()) != 0 ||
        mbedtls_x509write_crt_set_issuer_name(&writer.crt, subject.c_str()) != 0 ||
        mbedtls_x509write_crt_set_serial_raw(
            &writer.crt, reinterpret_cast<unsigned char*>(serial.data()), serial.size()) != 0 ||
        mbedtls_x509write_crt_set_validity(&writer.crt, not_before.c_str(), not_after.c_str()) !=
            0 ||
        mbedtls_x509write_crt_set_basic_constraints(&writer.crt, 0, -1) != 0) {
        throw TlsError("could not describe the TLS identity's certificate");
    }
    std::array<unsigned char, kPemBufferBytes> certificate_pem{};
    if (mbedtls_x509write_crt_pem(&writer.crt, certificate_pem.data(), certificate_pem.size(),
                                  mbedtls_ctr_drbg_random, generator.drbg()) != 0) {
        throw TlsError("could not sign the TLS identity's certificate");
    }
    return {std::string{reinterpret_cast<const char*>(key_pem.data())},
            std::string{reinterpret_cast<const char*>(certificate_pem.data())}};
}

}  // namespace

std::filesystem::path tls_dir(const std::filesystem::path& config_path) {
    return config_path.parent_path() / std::string{kTlsDirName};
}

std::filesystem::path identity_key_path(const std::filesystem::path& config_path) {
    return tls_dir(config_path) / std::string{kIdentityKeyFileName};
}

std::filesystem::path identity_cert_path(const std::filesystem::path& config_path) {
    return tls_dir(config_path) / std::string{kIdentityCertFileName};
}

std::string key_mode_refusal(const std::filesystem::path& key) {
    if (!harness::supports_private_modes()) {
        return {};
    }
    std::error_code code;
    const std::filesystem::file_status status = std::filesystem::status(key, code);
    if (code || !std::filesystem::exists(status)) {
        return {};  // the read says it is missing
    }
    const std::filesystem::perms mode = status.permissions() & std::filesystem::perms::mask;
    const bool leaks =
        (mode & (std::filesystem::perms::group_all | std::filesystem::perms::others_all)) !=
        std::filesystem::perms::none;
    if (!leaks) {
        return {};
    }
    return "the TLS private key at " + key.string() +
           " is readable by other users; make it private first: " +
           harness::render(harness::SuggestedCommand{
               .program = "chmod", .verbs = {"600"}, .parts = {harness::operand(key.string())}});
}

std::string pin_of(std::string_view certificate_pem) {
    const std::string pem{certificate_pem};
    Chain chain;
    parse_certificate(chain, pem, "the certificate");
    return pin_of_chain(chain);
}

std::optional<Identity> load_self_signed(const std::filesystem::path& config_path) {
    const std::filesystem::path key = identity_key_path(config_path);
    const std::filesystem::path certificate = identity_cert_path(config_path);
    std::error_code code;
    const bool key_exists = std::filesystem::exists(key, code);
    const bool certificate_exists = std::filesystem::exists(certificate, code);
    if (!key_exists && !certificate_exists) {
        return std::nullopt;
    }
    if (key_exists != certificate_exists) {
        throw TlsError("the TLS identity in " + tls_dir(config_path).string() + " is half there (" +
                       (key_exists ? certificate : key).filename().string() +
                       " is missing); remove the other file to make a new identity -- every "
                       "device then pairs again");
    }
    return read_pair(certificate, key, /*supplied=*/false);
}

Identity load_or_create_self_signed(const std::filesystem::path& config_path,
                                    std::string_view subject_host) {
    if (std::optional<Identity> existing = load_self_signed(config_path)) {
        return *existing;
    }
    auto [key_pem, certificate_pem] = make_self_signed(subject_host);
    const std::filesystem::path key = identity_key_path(config_path);
    const std::filesystem::path certificate = identity_cert_path(config_path);
    try {
        std::filesystem::create_directories(tls_dir(config_path));
        // The key is 0600 before its first byte; the certificate is public.
        harness::write_file_atomically(key, key_pem, /*private_mode=*/true);
        harness::write_file_atomically(certificate, certificate_pem);
    } catch (const std::exception& e) {
        throw TlsError("could not write the TLS identity in " + tls_dir(config_path).string() +
                       ": " + e.what());
    }
    Identity identity;
    identity.private_key_pem = std::move(key_pem);
    identity.certificate_pem = std::move(certificate_pem);
    identity.pin = pin_of(identity.certificate_pem);
    identity.key_path = key;
    identity.certificate_path = certificate;
    identity.generated = true;
    return identity;
}

Identity load_supplied(const std::filesystem::path& certificate_path,
                       const std::filesystem::path& key_path) {
    return read_pair(certificate_path, key_path, /*supplied=*/true);
}

void initialize_crypto() {
    static std::once_flag once;
    static psa_status_t status = PSA_SUCCESS;
    std::call_once(once, [] { status = psa_crypto_init(); });
    if (status != PSA_SUCCESS) {
        throw TlsError("could not initialise the TLS library's crypto");
    }
}

std::string random_bytes(std::size_t count) {
    Generator generator;
    std::string out(count, '\0');
    std::size_t offset = 0;
    while (offset < count) {
        const std::size_t chunk =
            std::min<std::size_t>(count - offset, MBEDTLS_CTR_DRBG_MAX_REQUEST);
        if (mbedtls_ctr_drbg_random(generator.drbg(),
                                    reinterpret_cast<unsigned char*>(out.data() + offset),
                                    chunk) != 0) {
            throw TlsError("the random number generator failed");
        }
        offset += chunk;
    }
    return out;
}

std::string hmac_sha256_hex(std::string_view key, std::string_view message) {
    std::array<unsigned char, 32> digest{};
    const mbedtls_md_info_t* info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (info == nullptr ||
        mbedtls_md_hmac(info, reinterpret_cast<const unsigned char*>(key.data()), key.size(),
                        reinterpret_cast<const unsigned char*>(message.data()), message.size(),
                        digest.data()) != 0) {
        throw TlsError("could not compute an HMAC-SHA256");
    }
    std::ostringstream out;
    out << std::hex << std::setfill('0');
    for (const unsigned char byte : digest) {
        out << std::setw(2) << static_cast<unsigned>(byte);
    }
    return out.str();
}

}  // namespace apogee::tls
