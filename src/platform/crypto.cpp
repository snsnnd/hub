#include "platform/crypto.hpp"

#include "contracts/error.hpp"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <array>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <optional>
#include <sstream>

namespace hub::platform {
namespace {

constexpr std::string_view password_prefix = "scrypt$32768$8$1$";

[[noreturn]] void CryptoFailure() {
    throw ApiError(500, "CRYPTO_ERROR", "密码处理失败");
}

std::string Hex(const unsigned char* bytes, std::size_t size) {
    constexpr char alphabet[] = "0123456789abcdef";
    std::string encoded(size * 2, '0');
    for (std::size_t i = 0; i < size; ++i) {
        encoded[i * 2] = alphabet[bytes[i] >> 4];
        encoded[i * 2 + 1] = alphabet[bytes[i] & 15];
    }
    return encoded;
}

bool Unhex(std::string_view text, unsigned char* output, std::size_t size) {
    if (text.size() != size * 2) {
        return false;
    }
    const auto digit = [](char character) -> int {
        if (character >= '0' && character <= '9') {
            return character - '0';
        }
        if (character >= 'a' && character <= 'f') {
            return character - 'a' + 10;
        }
        return -1;
    };
    for (std::size_t i = 0; i < size; ++i) {
        const int high = digit(text[i * 2]);
        const int low = digit(text[i * 2 + 1]);
        if (high < 0 || low < 0) {
            return false;
        }
        output[i] = static_cast<unsigned char>((high << 4) | low);
    }
    return true;
}

std::array<unsigned char, 32> Derive(std::string_view password,
                                      const std::array<unsigned char, 16>& salt) {
    std::array<unsigned char, 32> key{};
    const char* bytes = password.empty() ? "" : password.data();
    if (EVP_PBE_scrypt(bytes, password.size(), salt.data(), salt.size(),
                       32768, 8, 1, 64ULL * 1024 * 1024, key.data(), key.size()) != 1) {
        CryptoFailure();
    }
    return key;
}

}

std::string NewId() {
    std::array<unsigned char, 16> bytes{};
    if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) {
        CryptoFailure();
    }
    bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0f) | 0x40);
    bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3f) | 0x80);
    const std::string hex = Hex(bytes.data(), bytes.size());
    return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" +
           hex.substr(16, 4) + "-" + hex.substr(20);
}

std::string NewToken() {
    std::array<unsigned char, 32> bytes{};
    if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) {
        CryptoFailure();
    }
    return Hex(bytes.data(), bytes.size());
}

std::string TokenDigest(std::string_view token) {
    std::array<unsigned char, 32> digest{};
    unsigned int length{};
    if (EVP_Digest(token.data(), token.size(), digest.data(), &length, EVP_sha256(), nullptr) != 1 ||
        length != digest.size()) {
        CryptoFailure();
    }
    return Hex(digest.data(), digest.size());
}

std::string HashPassword(std::string_view password) {
    std::array<unsigned char, 16> salt{};
    if (RAND_bytes(salt.data(), static_cast<int>(salt.size())) != 1) {
        CryptoFailure();
    }
    auto key = Derive(password, salt);
    const std::string encoded = std::string(password_prefix) + Hex(salt.data(), salt.size()) + "$" +
                                Hex(key.data(), key.size());
    OPENSSL_cleanse(key.data(), key.size());
    return encoded;
}

bool VerifyPassword(std::string_view password, std::string_view encoded) {
    constexpr std::size_t salt_hex_size = 32;
    constexpr std::size_t key_hex_size = 64;
    if (!encoded.starts_with(password_prefix) ||
        encoded.size() != password_prefix.size() + salt_hex_size + 1 + key_hex_size) {
        return false;
    }
    const std::size_t separator = password_prefix.size() + salt_hex_size;
    if (encoded[separator] != '$') {
        return false;
    }
    std::array<unsigned char, 16> salt{};
    std::array<unsigned char, 32> expected{};
    if (!Unhex(encoded.substr(password_prefix.size(), salt_hex_size), salt.data(), salt.size()) ||
        !Unhex(encoded.substr(separator + 1), expected.data(), expected.size())) {
        return false;
    }
    auto actual = Derive(password, salt);
    const bool equal = CRYPTO_memcmp(actual.data(), expected.data(), actual.size()) == 0;
    OPENSSL_cleanse(actual.data(), actual.size());
    OPENSSL_cleanse(expected.data(), expected.size());
    return equal;
}

std::int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string FormatTime(std::int64_t milliseconds) {
    auto seconds = milliseconds / 1000;
    auto remainder = milliseconds % 1000;
    if (remainder < 0) {
        remainder += 1000;
        --seconds;
    }
    const auto instant = static_cast<std::time_t>(seconds);
    std::tm utc{};
#ifdef _WIN32
    if (gmtime_s(&utc, &instant) != 0) {
        throw ApiError(500, "CLOCK_ERROR", "时间转换失败");
    }
#else
    if (gmtime_r(&instant, &utc) == nullptr) {
        throw ApiError(500, "CLOCK_ERROR", "时间转换失败");
    }
#endif
    std::ostringstream stream;
    stream << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S") << '.'
           << std::setw(3) << std::setfill('0') << remainder << 'Z';
    return stream.str();
}

std::string Base64Encode(std::string_view input) {
    constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string encoded;
    encoded.reserve((input.size() + 2) / 3 * 4);
    std::size_t offset{};
    while (offset + 3 <= input.size()) {
        const auto first = static_cast<unsigned char>(input[offset]);
        const auto second = static_cast<unsigned char>(input[offset + 1]);
        const auto third = static_cast<unsigned char>(input[offset + 2]);
        encoded.push_back(alphabet[first >> 2]);
        encoded.push_back(alphabet[((first & 0x03) << 4) | (second >> 4)]);
        encoded.push_back(alphabet[((second & 0x0f) << 2) | (third >> 6)]);
        encoded.push_back(alphabet[third & 0x3f]);
        offset += 3;
    }
    const auto remaining = input.size() - offset;
    if (remaining == 1) {
        const auto first = static_cast<unsigned char>(input[offset]);
        encoded.push_back(alphabet[first >> 2]);
        encoded.push_back(alphabet[(first & 0x03) << 4]);
        encoded.append("==");
    } else if (remaining == 2) {
        const auto first = static_cast<unsigned char>(input[offset]);
        const auto second = static_cast<unsigned char>(input[offset + 1]);
        encoded.push_back(alphabet[first >> 2]);
        encoded.push_back(alphabet[((first & 0x03) << 4) | (second >> 4)]);
        encoded.push_back(alphabet[(second & 0x0f) << 2]);
        encoded.push_back('=');
    }
    return encoded;
}

std::optional<std::string> Base64Decode(std::string_view input) {
    const auto value = [](char byte) -> int {
        if (byte >= 'A' && byte <= 'Z') return byte - 'A';
        if (byte >= 'a' && byte <= 'z') return byte - 'a' + 26;
        if (byte >= '0' && byte <= '9') return byte - '0' + 52;
        if (byte == '+') return 62;
        if (byte == '/') return 63;
        return -1;
    };
    std::string output;
    output.reserve(input.size() / 4 * 3);
    std::uint32_t accumulator{};
    int bits{};
    for (const char byte : input) {
        if (byte == '=') break;
        const int decoded = value(byte);
        if (decoded < 0) return std::nullopt;
        accumulator = (accumulator << 6) | static_cast<std::uint32_t>(decoded);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            output.push_back(static_cast<char>((accumulator >> bits) & 0xff));
        }
    }
    return output;
}

}
