#pragma once

#include "contracts/error.hpp"

#include <string>
#include <string_view>

namespace hub::platform {

// Apply the same portable path policy on Linux and Windows. Do not interpret
// Windows drive-relative paths, alternate streams or device aliases as filenames.
inline void ValidatePortableRelativePath(std::string_view path, const char* label) {
    const auto invalid = [&] {
        throw ApiError(400, "INVALID_ARGUMENT", std::string(label) + " is not a safe portable relative path");
    };
    if (path.empty() || path.size() > 1024 || path.front() == '/') invalid();
    std::size_t start{};
    for (;;) {
        const auto end = path.find('/', start);
        const auto segment = path.substr(start, end == std::string_view::npos ? end : end - start);
        if (segment.empty() || segment == "." || segment == ".." ||
            segment.back() == '.' || segment.back() == ' ') invalid();
        for (const unsigned char byte : segment) {
            if (byte < 0x20 || byte == 0x7f || byte == '\\' || byte == ':' || byte == '<' ||
                byte == '>' || byte == '"' || byte == '|' || byte == '?' || byte == '*') invalid();
        }
        auto stem = std::string(segment.substr(0, segment.find('.')));
        while (!stem.empty() && (stem.back() == ' ' || stem.back() == '.')) stem.pop_back();
        for (char& byte : stem) {
            if (byte >= 'a' && byte <= 'z') byte = static_cast<char>(byte - 'a' + 'A');
        }
        if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
            stem == "CONIN$" || stem == "CONOUT$") invalid();
        if (stem.rfind("COM", 0) == 0 || stem.rfind("LPT", 0) == 0) {
            const auto suffix = std::string_view(stem).substr(3);
            if ((suffix.size() == 1 && suffix[0] >= '1' && suffix[0] <= '9') ||
                suffix == "\xc2\xb9" || suffix == "\xc2\xb2" || suffix == "\xc2\xb3") invalid();
        }
        if (end == std::string_view::npos) return;
        start = end + 1;
    }
}

} // namespace hub::platform
