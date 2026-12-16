#pragma once

#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace hub::repository { struct GitHttpResponse; }

// Implementation-only utilities shared by the GitService domain translation units.
namespace hub::repository::git_detail {

std::string PathString(const std::filesystem::path& path);
[[noreturn]] void GitUnavailable();
std::string TrimLine(std::string value);
bool IsOid(std::string_view value);
std::string LowerOid(std::string value);
std::string Utf8Safe(const std::string& value);
// Parses only the bounded CGI header; the body remains in the anonymous temporary file.
GitHttpResponse ParseGitHttpResponse(std::shared_ptr<std::FILE> output, std::size_t size);

} // namespace hub::repository::git_detail
