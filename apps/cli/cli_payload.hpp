#pragma once

#include <string>
#include <string_view>

namespace hub::cli {

std::string ReadFileBytes(const std::string& path);
std::string FileNameOf(const std::string& path);
std::string MultipartBody(const std::string& boundary, const std::string& filename,
                          const std::string& content_type, const std::string& content);
std::string Base64Decode(std::string_view text);

}
