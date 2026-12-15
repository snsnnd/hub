#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace hub::cli {

struct Config {
    std::string server_url;
    std::string username;
    std::string token;
    std::string token_expires_at;
};

std::string NowIso();
std::filesystem::path ResolveConfigPath(const std::optional<std::string>& flag);
Config LoadConfig(const std::filesystem::path& path);
void StoreConfig(const std::filesystem::path& path, const Config& config);

}
