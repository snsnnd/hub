#include "ssh/public_key.hpp"

#include "contracts/error.hpp"
#include "platform/crypto.hpp"

#include <openssl/evp.h>

#include <array>
#include <cctype>
#include <limits>

namespace hub::ssh {
namespace {

constexpr std::size_t kMaxPublicKeyText = 8192;
constexpr std::string_view kEd25519 = "ssh-ed25519";

[[noreturn]] void InvalidKey(const std::string& message) {
    throw ApiError(400, "SSH_PUBLIC_KEY_INVALID", message);
}

void AppendU32(std::string& output, std::uint32_t value) {
    output.push_back(static_cast<char>((value >> 24) & 0xff));
    output.push_back(static_cast<char>((value >> 16) & 0xff));
    output.push_back(static_cast<char>((value >> 8) & 0xff));
    output.push_back(static_cast<char>(value & 0xff));
}

void AppendString(std::string& output, std::string_view value) {
    if (value.size() > std::numeric_limits<std::uint32_t>::max()) {
        InvalidKey("SSH public key field is too large");
    }
    AppendU32(output, static_cast<std::uint32_t>(value.size()));
    output.append(value.data(), value.size());
}

class Reader {
public:
    explicit Reader(std::string_view input) : input_(input) {}

    bool Empty() const { return offset_ == input_.size(); }

    std::uint32_t U32() {
        if (input_.size() - offset_ < 4) InvalidKey("SSH public key is truncated");
        const auto* bytes = reinterpret_cast<const unsigned char*>(input_.data() + offset_);
        offset_ += 4;
        return (static_cast<std::uint32_t>(bytes[0]) << 24) |
               (static_cast<std::uint32_t>(bytes[1]) << 16) |
               (static_cast<std::uint32_t>(bytes[2]) << 8) |
               static_cast<std::uint32_t>(bytes[3]);
    }

    std::string String() {
        const auto length = U32();
        if (input_.size() - offset_ < length) InvalidKey("SSH public key is truncated");
        std::string value(input_.substr(offset_, length));
        offset_ += length;
        return value;
    }

private:
    std::string_view input_;
    std::size_t offset_{};
};

} // namespace

PublicKey MakeEd25519PublicKey(const std::vector<std::uint8_t>& key) {
    if (key.size() != 32) {
        throw ApiError(500, "CRYPTO_ERROR", "Invalid Ed25519 public key length");
    }
    PublicKey parsed;
    parsed.key = key;
    AppendString(parsed.blob, kEd25519);
    AppendString(parsed.blob, std::string_view(reinterpret_cast<const char*>(key.data()), key.size()));
    parsed.fingerprint = FingerprintOfBlob(parsed.blob);
    return parsed;
}

std::string FingerprintOfBlob(std::string_view blob) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int length{};
    if (EVP_Digest(blob.data(), blob.size(), digest.data(), &length, EVP_sha256(), nullptr) != 1 ||
        length != 32) {
        throw ApiError(500, "CRYPTO_ERROR", "Unable to hash SSH public key");
    }
    auto encoded = platform::Base64Encode(
        std::string_view(reinterpret_cast<const char*>(digest.data()), length));
    while (!encoded.empty() && encoded.back() == '=') encoded.pop_back();
    return "SHA256:" + encoded;
}

PublicKey ParseOpenSshPublicKey(std::string_view text) {
    if (text.empty()) InvalidKey("SSH public key is empty");
    if (text.size() > kMaxPublicKeyText) InvalidKey("SSH public key exceeds 8192 bytes");
    if (text.find('\n') != std::string_view::npos || text.find('\r') != std::string_view::npos ||
        text.find('\0') != std::string_view::npos) {
        InvalidKey("SSH public key must be a single line");
    }

    std::size_t offset{};
    while (offset < text.size() && (text[offset] == ' ' || text[offset] == '\t')) ++offset;
    std::size_t type_end = offset;
    while (type_end < text.size() && text[type_end] != ' ' && text[type_end] != '\t') ++type_end;
    if (type_end == offset) InvalidKey("SSH public key type is missing");
    const auto type = text.substr(offset, type_end - offset);
    if (type != kEd25519) InvalidKey("Only ssh-ed25519 public keys are supported");

    std::size_t base64_begin = type_end;
    while (base64_begin < text.size() && (text[base64_begin] == ' ' || text[base64_begin] == '\t')) {
        ++base64_begin;
    }
    std::size_t base64_end = base64_begin;
    while (base64_end < text.size() && text[base64_end] != ' ' && text[base64_end] != '\t') {
        ++base64_end;
    }
    if (base64_end == base64_begin) InvalidKey("SSH public key material is missing");

    const auto decoded = platform::Base64Decode(text.substr(base64_begin, base64_end - base64_begin));
    if (!decoded) InvalidKey("SSH public key is not valid base64");

    Reader reader(*decoded);
    const auto wire_type = reader.String();
    if (wire_type != kEd25519) InvalidKey("SSH public key wire type must be ssh-ed25519");
    const auto key_text = reader.String();
    if (!reader.Empty()) InvalidKey("SSH public key has trailing data");
    if (key_text.size() != 32) InvalidKey("Ed25519 public keys must be 32 bytes");

    std::vector<std::uint8_t> key(key_text.begin(), key_text.end());
    return MakeEd25519PublicKey(key);
}

std::string OpenSshPublicKeyText(const PublicKey& key) {
    return std::string(kEd25519) + " " + platform::Base64Encode(key.blob);
}

} // namespace hub::ssh
