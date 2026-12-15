#pragma once

#include <filesystem>
#include <string>
#include <string_view>

// Implementation-only utilities shared by the GitService domain translation units.
namespace hub::repository::git_detail {

std::string PathString(const std::filesystem::path& path);
[[noreturn]] void GitUnavailable();
std::string TrimLine(std::string value);
bool IsOid(std::string_view value);
std::string LowerOid(std::string value);
std::string Utf8Safe(const std::string& value);

} // namespace hub::repository::git_detail
