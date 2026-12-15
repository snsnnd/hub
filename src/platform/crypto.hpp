#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace hub::platform {

std::string NewId();
std::string NewToken();
std::string TokenDigest(std::string_view token);
std::string HashPassword(std::string_view password);
bool VerifyPassword(std::string_view password, std::string_view encoded);
std::int64_t NowMs();
std::string FormatTime(std::int64_t milliseconds);
std::string Base64Encode(std::string_view input);
std::optional<std::string> Base64Decode(std::string_view input);

}
