#include "ssh/certificate.hpp"

#include "contracts/error.hpp"
#include "platform/crypto.hpp"

#include <openssl/pem.h>
#include <openssl/rand.h>

#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace hub::ssh {
namespace {

constexpr std::string_view kEd25519 = "ssh-ed25519";
constexpr std::string_view kCertificateType = "ssh-ed25519-cert-v01@openssh.com";
constexpr std::uint32_t kUserCertificateType = 1;
constexpr std::size_t kNonceSize = 32;
constexpr std::size_t kEd25519SignatureSize = 64;

[[noreturn]] void CryptoFailure() {
    throw ApiError(500, "CRYPTO_ERROR", "SSH CA operation failed");
}

[[noreturn]] void ParseFailure(const std::string& message) {
    throw std::runtime_error(message);
}

struct BioDeleter {
    void operator()(BIO* bio) const { BIO_free(bio); }
};
using BioPtr = std::unique_ptr<BIO, BioDeleter>;

struct MdCtxDeleter {
    void operator()(EVP_MD_CTX* ctx) const { EVP_MD_CTX_free(ctx); }
};
using MdCtxPtr = std::unique_ptr<EVP_MD_CTX, MdCtxDeleter>;

struct PkeyDeleter {
    void operator()(EVP_PKEY* key) const { EVP_PKEY_free(key); }
};
using PkeyPtr = std::unique_ptr<EVP_PKEY, PkeyDeleter>;

void AppendU32(std::string& output, std::uint32_t value) {
    output.push_back(static_cast<char>((value >> 24) & 0xff));
    output.push_back(static_cast<char>((value >> 16) & 0xff));
    output.push_back(static_cast<char>((value >> 8) & 0xff));
    output.push_back(static_cast<char>(value & 0xff));
}

void AppendU64(std::string& output, std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8) {
        output.push_back(static_cast<char>((value >> shift) & 0xff));
    }
}

void AppendString(std::string& output, std::string_view value) {
    if (value.size() > std::numeric_limits<std::uint32_t>::max()) {
        ParseFailure("SSH certificate field is too large");
    }
    AppendU32(output, static_cast<std::uint32_t>(value.size()));
    output.append(value.data(), value.size());
}

class Reader {
public:
    explicit Reader(std::string_view input) : input_(input) {}

    std::size_t Offset() const { return offset_; }
    bool Empty() const { return offset_ == input_.size(); }

    std::uint32_t U32() {
        if (input_.size() - offset_ < 4) ParseFailure("SSH certificate is truncated");
        const auto* bytes = reinterpret_cast<const unsigned char*>(input_.data() + offset_);
        offset_ += 4;
        return (static_cast<std::uint32_t>(bytes[0]) << 24) |
               (static_cast<std::uint32_t>(bytes[1]) << 16) |
               (static_cast<std::uint32_t>(bytes[2]) << 8) |
               static_cast<std::uint32_t>(bytes[3]);
    }

    std::uint64_t U64() {
        if (input_.size() - offset_ < 8) ParseFailure("SSH certificate is truncated");
        const auto* bytes = reinterpret_cast<const unsigned char*>(input_.data() + offset_);
        std::uint64_t value{};
        for (int index = 0; index < 8; ++index) {
            value = (value << 8) | static_cast<std::uint64_t>(bytes[index]);
        }
        offset_ += 8;
        return value;
    }

    std::string String() {
        const auto length = U32();
        if (input_.size() - offset_ < length) ParseFailure("SSH certificate is truncated");
        std::string value(input_.substr(offset_, length));
        offset_ += length;
        return value;
    }

private:
    std::string_view input_;
    std::size_t offset_{};
};

PublicKey ParseKeyBlob(std::string_view blob) {
    Reader reader(blob);
    const auto type = reader.String();
    if (type != kEd25519) ParseFailure("Certificate key is not ssh-ed25519");
    const auto key_text = reader.String();
    if (!reader.Empty() || key_text.size() != 32) {
        ParseFailure("Certificate key wire encoding is invalid");
    }
    return MakeEd25519PublicKey(
        std::vector<std::uint8_t>(key_text.begin(), key_text.end()));
}

std::vector<std::string> SplitPrincipals(std::string_view principals) {
    std::vector<std::string> result;
    std::size_t start{};
    while (start <= principals.size()) {
        const auto end = principals.find(',', start);
        const auto part = principals.substr(
            start, end == std::string_view::npos ? std::string_view::npos : end - start);
        if (part.empty()) ParseFailure("Certificate principal list is invalid");
        result.emplace_back(part);
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    if (result.empty()) ParseFailure("Certificate principal list is empty");
    return result;
}

std::vector<std::string> ParseExtensions(const std::string& extensions) {
    std::vector<std::string> names;
    Reader reader(extensions);
    while (!reader.Empty()) {
        names.push_back(reader.String());
        reader.String(); // Extension contents are not interpreted here.
    }
    return names;
}

std::int64_t CheckedSeconds(std::uint64_t value) {
    if (value > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        ParseFailure("Certificate timestamp is out of range");
    }
    return static_cast<std::int64_t>(value);
}

std::pair<std::string_view, std::string_view> SplitCertificateLine(std::string_view text) {
    if (text.empty()) ParseFailure("SSH certificate is empty");
    if (text.find('\n') != std::string_view::npos || text.find('\r') != std::string_view::npos ||
        text.find('\0') != std::string_view::npos) {
        ParseFailure("SSH certificate must be a single line");
    }
    std::size_t type_end{};
    while (type_end < text.size() && text[type_end] != ' ' && text[type_end] != '\t') ++type_end;
    const auto type = text.substr(0, type_end);
    std::size_t begin = type_end;
    while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\t')) ++begin;
    std::size_t end = begin;
    while (end < text.size() && text[end] != ' ' && text[end] != '\t') ++end;
    if (end == begin) ParseFailure("SSH certificate body is missing");
    return {type, text.substr(begin, end - begin)};
}

} // namespace

void CertificateAuthority::GenerateKeyFile(const std::filesystem::path& path, bool force) {
    if (path.empty()) {
        throw ApiError(400, "INVALID_ARGUMENT", "SSH CA key path is required");
    }
    const bool exists = std::filesystem::exists(path);
    if (exists && !force) {
        throw ApiError(409, "ALREADY_EXISTS", "SSH CA key already exists");
    }
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code error;
        std::filesystem::create_directories(parent, error);
        if (error) {
            throw ApiError(400, "INVALID_ARGUMENT", "Unable to create the SSH CA key directory");
        }
    }

    PkeyPtr key;
    {
        EVP_PKEY_CTX* context = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
        if (context == nullptr) CryptoFailure();
        EVP_PKEY* generated = nullptr;
        const bool ok = EVP_PKEY_keygen_init(context) == 1 &&
                        EVP_PKEY_keygen(context, &generated) == 1 && generated != nullptr;
        EVP_PKEY_CTX_free(context);
        key.reset(generated);
        if (!ok) CryptoFailure();
    }

    const auto utf8 = path.u8string();
    BioPtr output(BIO_new_file(reinterpret_cast<const char*>(utf8.c_str()), "wb"));
    if (!output) CryptoFailure();
    if (PEM_write_bio_PKCS8PrivateKey(output.get(), key.get(), nullptr, nullptr, 0, nullptr,
                                      nullptr) != 1) {
        CryptoFailure();
    }
    output.reset();

    std::error_code error;
    std::filesystem::permissions(
        path,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace, error);
    if (error) {
        throw ApiError(500, "CRYPTO_ERROR", "Unable to restrict SSH CA key permissions");
    }
}

CertificateAuthority CertificateAuthority::Load(const std::filesystem::path& path) {
    if (path.empty()) {
        throw ApiError(503, "SSH_CA_UNAVAILABLE", "SSH CA key is not configured");
    }
    const auto utf8 = path.u8string();
    BioPtr input(BIO_new_file(reinterpret_cast<const char*>(utf8.c_str()), "rb"));
    if (!input) {
        throw ApiError(503, "SSH_CA_UNAVAILABLE", "SSH CA key could not be read");
    }
    EVP_PKEY* loaded = PEM_read_bio_PrivateKey(input.get(), nullptr, nullptr, nullptr);
    if (loaded == nullptr) {
        throw ApiError(503, "SSH_CA_UNAVAILABLE", "SSH CA key could not be parsed");
    }
    std::shared_ptr<EVP_PKEY> key(loaded, PkeyDeleter{});
    if (EVP_PKEY_is_a(key.get(), "ED25519") != 1) {
        throw ApiError(503, "SSH_CA_UNAVAILABLE", "SSH CA key must be Ed25519");
    }

    std::int64_t created_at{};
    std::error_code error;
    const auto modified = std::filesystem::last_write_time(path, error);
    if (!error) {
        const auto adjusted =
            std::chrono::system_clock::now() +
            (modified - std::filesystem::file_time_type::clock::now());
        created_at = std::chrono::duration_cast<std::chrono::milliseconds>(
                         adjusted.time_since_epoch())
                         .count();
    }
    return CertificateAuthority(std::move(key), created_at);
}

PublicKey CertificateAuthority::PublicKeyValue() const {
    if (!key_) throw ApiError(503, "SSH_CA_UNAVAILABLE", "SSH CA key is not configured");
    std::size_t length{};
    if (EVP_PKEY_get_raw_public_key(key_.get(), nullptr, &length) != 1 || length != 32) {
        CryptoFailure();
    }
    std::vector<std::uint8_t> raw(length);
    if (EVP_PKEY_get_raw_public_key(key_.get(), raw.data(), &length) != 1 || length != 32) {
        CryptoFailure();
    }
    raw.resize(length);
    return MakeEd25519PublicKey(raw);
}

std::string CertificateAuthority::PublicKeyText() const {
    return OpenSshPublicKeyText(PublicKeyValue());
}

std::string CertificateAuthority::Fingerprint() const {
    return PublicKeyValue().fingerprint;
}

std::string CertificateAuthority::PublicKeyBlob() const {
    return PublicKeyValue().blob;
}

std::string CertificateAuthority::SignUserCertificate(
    const CertificateRequest& request) const {
    if (!key_) throw ApiError(503, "SSH_CA_UNAVAILABLE", "SSH CA key is not configured");
    if (request.valid_before <= request.valid_after) {
        throw ApiError(400, "INVALID_ARGUMENT", "Certificate validity interval is invalid");
    }
    if (request.principal.empty() || request.key_id.empty()) {
        throw ApiError(400, "INVALID_ARGUMENT", "Certificate key id and principal are required");
    }

    std::array<unsigned char, kNonceSize> nonce{};
    if (RAND_bytes(nonce.data(), static_cast<int>(nonce.size())) != 1) CryptoFailure();

    std::string certificate;
    AppendString(certificate, kCertificateType);
    AppendString(certificate, std::string_view(
                                  reinterpret_cast<const char*>(nonce.data()), nonce.size()));
    // For ssh-ed25519 certificates the subject public key is the raw 32-byte
    // key string, not the usual nested "ssh-ed25519" algorithm blob.
    AppendString(certificate,
                 std::string_view(reinterpret_cast<const char*>(request.subject.key.data()),
                                  request.subject.key.size()));
    AppendU64(certificate, request.serial);
    AppendU32(certificate, kUserCertificateType);
    AppendString(certificate, request.key_id);

    // OpenSSH encodes the principal name-list as a nested string: the outer
    // certificate field is a string whose payload is a name-list string.
    std::string principals;
    AppendString(principals, request.principal);
    AppendString(certificate, principals);

    AppendU64(certificate, static_cast<std::uint64_t>(request.valid_after));
    AppendU64(certificate, static_cast<std::uint64_t>(request.valid_before));

    AppendString(certificate, ""); // critical options

    std::string extensions;
    AppendString(extensions, "permit-pty");
    AppendString(extensions, "");
    AppendString(certificate, extensions);

    AppendString(certificate, ""); // reserved

    const auto ca_blob = PublicKeyValue().blob;
    AppendString(certificate, ca_blob);

    // The signature covers the certificate through the CA public key, but not
    // the trailing signature field.
    const std::string signed_data = certificate;

    MdCtxPtr context(EVP_MD_CTX_new());
    if (!context) CryptoFailure();
    if (EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, key_.get()) != 1) {
        CryptoFailure();
    }
    std::vector<unsigned char> signature(kEd25519SignatureSize);
    std::size_t signature_length = signature.size();
    if (EVP_DigestSign(context.get(), signature.data(), &signature_length,
                       reinterpret_cast<const unsigned char*>(signed_data.data()),
                       signed_data.size()) != 1) {
        CryptoFailure();
    }
    signature.resize(signature_length);

    std::string signature_blob;
    AppendString(signature_blob, kEd25519);
    AppendString(signature_blob,
                 std::string_view(reinterpret_cast<const char*>(signature.data()),
                                  signature.size()));
    AppendString(certificate, signature_blob);

    return std::string(kCertificateType) + " " +
           platform::Base64Encode(certificate);
}

ParsedCertificate ParseAndVerifyCertificate(std::string_view certificate_text) {
    const auto [type, encoded] = SplitCertificateLine(certificate_text);
    if (type != kCertificateType) ParseFailure("Not an ssh-ed25519 user certificate");

    const auto decoded = platform::Base64Decode(encoded);
    if (!decoded) ParseFailure("SSH certificate body is not valid base64");

    Reader reader(*decoded);
    if (reader.String() != kCertificateType) ParseFailure("Certificate wire type mismatch");
    reader.String(); // nonce

    ParsedCertificate parsed;
    const auto subject_key = reader.String();
    if (subject_key.size() != 32) ParseFailure("Certificate subject key is not Ed25519");
    parsed.subject = MakeEd25519PublicKey(
        std::vector<std::uint8_t>(subject_key.begin(), subject_key.end()));
    parsed.serial = reader.U64();
    parsed.type = reader.U32();
    parsed.key_id = reader.String();
    {
        Reader principal_reader(reader.String());
        const auto names = principal_reader.String();
        if (!principal_reader.Empty()) ParseFailure("Certificate principal list is malformed");
        parsed.principals = SplitPrincipals(names);
    }
    parsed.valid_after = CheckedSeconds(reader.U64());
    parsed.valid_before = CheckedSeconds(reader.U64());
    reader.String(); // critical options
    parsed.extensions = ParseExtensions(reader.String());
    reader.String(); // reserved
    parsed.ca = ParseKeyBlob(reader.String());

    const auto signed_end = reader.Offset();
    const auto signature_blob = reader.String();
    if (!reader.Empty()) ParseFailure("SSH certificate has trailing data");

    Reader signature_reader(signature_blob);
    if (signature_reader.String() != kEd25519) ParseFailure("Unsupported certificate signature");
    const auto signature = signature_reader.String();
    if (!signature_reader.Empty() || signature.size() != kEd25519SignatureSize) {
        ParseFailure("Certificate signature is invalid");
    }

    PkeyPtr ca_key(EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, parsed.ca.key.data(),
                                               parsed.ca.key.size()));
    if (!ca_key) CryptoFailure();
    MdCtxPtr context(EVP_MD_CTX_new());
    if (!context) CryptoFailure();
    if (EVP_DigestVerifyInit(context.get(), nullptr, nullptr, nullptr, ca_key.get()) != 1) {
        CryptoFailure();
    }
    const int verified = EVP_DigestVerify(
        context.get(), reinterpret_cast<const unsigned char*>(signature.data()), signature.size(),
        reinterpret_cast<const unsigned char*>(decoded->data()), signed_end);
    if (verified != 1) ParseFailure("SSH certificate signature verification failed");
    parsed.signature_valid = true;
    return parsed;
}

} // namespace hub::ssh
