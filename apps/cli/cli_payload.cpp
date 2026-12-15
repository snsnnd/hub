#include "cli_payload.hpp"

#include "cli_error.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace hub::cli {

std::string ReadFileBytes(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw CliError(2, "USAGE", "Cannot read file: " + path);
    }
    return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

std::string FileNameOf(const std::string& path) {
    const std::string name = std::filesystem::path(path).filename().string();
    return name.empty() ? std::string("attachment") : name;
}

std::string MultipartBody(const std::string& boundary, const std::string& filename,
                          const std::string& content_type, const std::string& content) {
    std::string escaped;
    escaped.reserve(filename.size());
    for (const char byte : filename) {
        escaped.push_back(byte == '"' || byte == '\r' || byte == '\n' ? '_' : byte);
    }
    std::string body;
    body += "--" + boundary + "\r\n";
    body += "Content-Disposition: form-data; name=\"file\"; filename=\"" + escaped + "\"\r\n";
    if (!content_type.empty()) {
        body += "Content-Type: " + content_type + "\r\n";
    }
    body += "\r\n";
    body += content;
    body += "\r\n--" + boundary + "--\r\n";
    return body;
}

std::string Base64Decode(std::string_view text) {
    std::array<int, 256> table{};
    table.fill(-1);
    constexpr const char* kAlphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int index = 0; index < 64; ++index) {
        table[static_cast<unsigned char>(kAlphabet[index])] = index;
    }
    std::string output;
    output.reserve(text.size() * 3 / 4);
    int buffer = 0;
    int bits = 0;
    for (const char character : text) {
        if (character == '=' || character == '\n' || character == '\r') {
            continue;
        }
        const int value = table[static_cast<unsigned char>(character)];
        if (value < 0) {
            throw CliError(1, "BAD_RESPONSE", "Invalid base64 in blob response");
        }
        buffer = (buffer << 6) | value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            output.push_back(static_cast<char>((buffer >> bits) & 0xFF));
        }
    }
    return output;
}

}
